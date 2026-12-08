/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibWeb/Compositor/CompositorHost.h>
#include <LibWeb/DOM/Document.h>
#include <LibWeb/HTML/EventLoop/EventLoop.h>
#include <LibWeb/HTML/LocalNavigable.h>
#include <LibWeb/Layout/Box.h>
#include <LibWeb/Page/Page.h>
#include <LibWeb/Page/PrintLayout.h>
#include <LibWeb/Painting/BoxViews.h>
#include <LibWeb/Painting/PaintFacts.h>

namespace Web {

// A document has no more pages than this, however tall it is.
static constexpr size_t maximum_page_count = 10'000;

// https://drafts.csswg.org/css-page-3/#spread-pseudos
// FIXME: The first page of a document whose principal writing direction is right-to-left is a left page.
static CSS::PageFacts page_facts(size_t index)
{
    return { .is_first = index == 0, .is_left = index % 2 == 1, .is_blank = false };
}

// The block size layout gives a page: that of its page area, but no less than a pixel, as a page without height would
// never reach the end of the document.
static CSSPixels page_block_size(CSS::PageGeometry const& geometry)
{
    return max(geometry.page_area().height(), CSSPixels(1));
}

// The least that content which shrinks to fit the width of its pages is zoomed by.
static constexpr double minimum_shrink_to_fit_factor = 0.5;

static CSSPixels zoomed_out(CSSPixels length, double scale)
{
    return CSSPixels::nearest_value_for(length.to_double() / scale);
}

PrintLayout::PrintLayout(Page& page, CSS::PageGeometry const& user_agent_geometry, PrintOptions const& options)
    : m_page(page)
    , m_navigable(page.local_traversable())
    , m_media_type_before_printing(page.media_type())
    , m_scale(options.scale)
{
    VERIFY(options.scale > 0);

    // NB: Layout for printing runs on the main thread, so the rendering update that flies has to land first.
    HTML::main_thread_event_loop().finish_rendering_update_in_flight();

    m_page.set_media_type(CSS::MediaType::Print);

    auto document = m_navigable->active_document();
    if (!document)
        return;

    // The @page rules that hold depend on the media queries of print media.
    document->update_style();
    auto geometry_of_page = [&](size_t index) {
        if (!options.page_rules_apply)
            return user_agent_geometry;
        return CSS::resolve_page_geometry(*document, page_facts(index), user_agent_geometry);
    };
    auto first_page = geometry_of_page(0);
    // NB: A page's geometry depends only on whether it is the first page and on which side of the spread it is, so
    //     the second and third pages stand for every left and right page.
    auto left_page_block_size = page_block_size(geometry_of_page(1));
    auto right_page_block_size = page_block_size(geometry_of_page(2));

    // The document is laid out across pages as tall as their page areas, all as wide as the page area of the first
    // page, which is also the initial containing block, of which the content is zoomed by the scale.
    // FIXME: Lay out each page at the inline size of its own page area.
    auto lay_out = [&] {
        if (m_navigable->is_laid_out_for_printing())
            m_navigable->restore_viewport_size_after_printing();
        HTML::LocalNavigable::PageBlockSizes page_block_sizes {
            .first = zoomed_out(page_block_size(first_page), m_scale),
            .left = zoomed_out(left_page_block_size, m_scale),
            .right = zoomed_out(right_page_block_size, m_scale),
        };
        auto page_area = first_page.page_area().size();
        m_layout_viewport_size = { zoomed_out(page_area.width(), m_scale), zoomed_out(page_area.height(), m_scale) };
        m_navigable->set_viewport_size_for_printing(m_layout_viewport_size, page_block_sizes);
        document->update_layout(DOM::UpdateLayoutReason::Printing);

        Layout::ForcedReadScope read { *document };
        if (auto const* layout_root = document->layout_node(read); layout_root && Painting::has_committed_box(*layout_root))
            return Painting::scrollable_overflow_rect(*layout_root).value_or({});
        return CSSPixelRect {};
    };
    auto content_rect = lay_out();

    // Content wider than the pages is zoomed out to fit their width, as far as it may be.
    if (options.shrinks_to_fit && content_rect.right() > m_layout_viewport_size.width()) {
        auto factor = max(m_layout_viewport_size.width().to_double() / content_rect.right().to_double(), minimum_shrink_to_fit_factor);
        m_scale *= factor;
        content_rect = lay_out();
    }

    CSSPixels y = 0;
    for (size_t index = 0; index < maximum_page_count; ++index) {
        auto geometry = index == 0 ? first_page : geometry_of_page(index);
        auto height = zoomed_out(page_block_size(geometry), m_scale);
        m_pages.append({ .geometry = geometry, .document_rect = { 0, y, m_layout_viewport_size.width(), height } });
        y += height;
        if (y >= content_rect.bottom())
            break;
    }
}

void PrintLayout::remove_pages_unless(Function<bool(size_t index)> const& predicate)
{
    size_t index = 0;
    m_pages.remove_all_matching([&](auto const&) { return !predicate(index++); });
}

Optional<ByteBuffer> PrintLayout::render_to_pdf(StringView title)
{
    auto document = m_navigable->active_document();
    if (!document || m_pages.is_empty() || !m_page.has_compositor_host())
        return {};

    Layout::ForcedReadScope read { *document };
    document->update_layout(DOM::UpdateLayoutReason::Printing);
    if (!document->has_committed_viewport_box())
        return {};
    document->update_highlight_states_if_needed(read);
    Painting::publish_image_map_area_facts_if_needed(read, *document);
    m_page.prepare_canvas_contexts_for_compositing();

    // The whole document is recorded once, apart from the frames the page presents, and each page draws its part.
    // NB: The recording is not cached, as it is of the layout for print media, which the page leaves.
    HTML::PaintConfig paint_config { .records_whole_document = true };
    if (!document->record_display_list(read, paint_config, Painting::PaintCommandCacheMode::ReadOnly))
        return {};

    Vector<float> pages;
    pages.ensure_capacity(m_pages.size() * 10);
    for (auto const& printed_page : m_pages) {
        auto const& geometry = printed_page.geometry;
        auto page_area = geometry.page_area();
        auto const& document_rect = printed_page.document_rect;
        for (auto value : { geometry.page_size.width(), geometry.page_size.height(),
                 page_area.x(), page_area.y(), page_area.width(), page_area.height(),
                 document_rect.x(), document_rect.y(), document_rect.width(), document_rect.height() })
            pages.unchecked_append(value.to_float());
    }

    auto const* host = document->layout_node_arena().host();
    auto device_pixels_per_css_pixel = static_cast<float>(m_page.client().device_pixels_per_css_pixel());
    return m_page.compositor_host().render_last_recording_to_pdf(*host, read, pages, device_pixels_per_css_pixel, title);
}

PrintLayout::~PrintLayout()
{
    if (m_navigable->is_laid_out_for_printing())
        m_navigable->restore_viewport_size_after_printing();
    m_page.set_media_type(m_media_type_before_printing);
}

}
