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

PrintLayout::PrintLayout(Page& page, CSS::PageGeometry const& user_agent_geometry)
    : m_page(page)
    , m_navigable(page.local_traversable())
    , m_media_type_before_printing(page.media_type())
{
    // NB: Layout for printing runs on the main thread, so the rendering update that flies has to land first.
    HTML::main_thread_event_loop().finish_rendering_update_in_flight();

    m_page.set_media_type(CSS::MediaType::Print);

    auto document = m_navigable->active_document();
    if (!document)
        return;

    // The @page rules that hold depend on the media queries of print media.
    document->update_style();
    auto first_page = CSS::resolve_page_geometry(*document, page_facts(0), user_agent_geometry);

    // Every page is laid out at the width of the page area of the first, which also gives the initial containing
    // block its height.
    m_layout_viewport_size = first_page.page_area().size();
    m_navigable->set_viewport_size_for_printing(m_layout_viewport_size);
    document->update_layout(DOM::UpdateLayoutReason::Printing);

    CSSPixels content_height = 0;
    {
        Layout::ForcedReadScope read { *document };
        if (auto const* layout_root = document->layout_node(read); layout_root && Painting::has_committed_box(*layout_root)) {
            if (auto overflow = Painting::scrollable_overflow_rect(*layout_root); overflow.has_value())
                content_height = overflow->bottom();
        }
    }

    CSSPixels y = 0;
    for (size_t index = 0; index < maximum_page_count; ++index) {
        auto geometry = index == 0 ? first_page : CSS::resolve_page_geometry(*document, page_facts(index), user_agent_geometry);
        auto page_area = geometry.page_area();
        // NB: A page area without height would never reach the end of the document.
        auto height = max(page_area.height(), CSSPixels(1));
        m_pages.append({ .geometry = geometry, .document_rect = { 0, y, page_area.width(), height } });
        y += height;
        if (y >= content_height)
            break;
    }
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
