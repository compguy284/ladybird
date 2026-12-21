/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibGfx/Bitmap.h>
#include <LibWeb/Compositor/CompositorHost.h>
#include <LibWeb/DOM/Document.h>
#include <LibWeb/DOM/RustFFI.h>
#include <LibWeb/HTML/LocalNavigable.h>
#include <LibWeb/Layout/ForcedReadScope.h>
#include <LibWeb/Layout/LayoutRustFFI.h>
#include <LibWeb/Page/Page.h>
#include <LibWeb/Page/PageState.h>
#include <LibWeb/Page/PrintLayout.h>
#include <LibWeb/Painting/PaintingRustBridge.h>

namespace Web {

PrintLayout::PrintLayout(Page& page, CSS::PageGeometry const& user_agent_geometry)
    : m_page(page)
    , m_media_type_before_printing(page.media_type())
{
    m_page.set_media_type(CSS::MediaType::Print);
    if (!m_page.has_local_traversable())
        return;
    m_navigable = m_page.local_traversable();
    auto document = m_navigable->active_document();
    if (!document)
        return;

    // NB: The @page rules that apply are those of the document as presented on print media.
    document->update_style();

    // FIXME: Lay out each page in a page area of its own size, where the @page rules give the pages different ones.
    m_page_area_size = CSS::resolve_page_geometry(*document, user_agent_geometry, 0).page_area().size();
    m_navigable->set_page_area_size_for_printing(m_page_area_size);

    // Scripts hear that the document matches print media before it is printed.
    web_media_query_lists_evaluate_and_report_changes(*document);
    document = m_navigable->active_document();
    if (!document)
        return;
    document->update_layout(DOM::UpdateLayoutReason::PrintLayout);

    // NB: A document that has no box, as one without a document element, still prints on a page.
    auto page_count = max<size_t>(1, Layout::RustFFI::render_state_committed_page_count(document->render_host()));
    m_pages.ensure_capacity(page_count);
    for (size_t index = 0; index < page_count; ++index) {
        m_pages.unchecked_append({
            .geometry = CSS::resolve_page_geometry(*document, user_agent_geometry, index),
            .document_rect = { 0, m_page_area_size.height() * static_cast<int>(index), m_page_area_size.width(), m_page_area_size.height() },
        });
    }
}

PrintLayout::~PrintLayout()
{
    if (m_navigable)
        m_navigable->set_page_area_size_for_printing({});
    m_page.set_media_type(m_media_type_before_printing);

    // Scripts hear that the document is presented on the screen again once it is printed.
    if (m_navigable) {
        if (auto document = m_navigable->active_document())
            web_media_query_lists_evaluate_and_report_changes(*document);
    }
}

RefPtr<PrintedDocument> PrintLayout::record() const
{
    if (!m_navigable || !m_page.has_compositor_host())
        return {};
    auto document = m_navigable->active_document();
    if (!document)
        return {};

    Layout::ForcedReadScope read { *document };
    document->update_layout(DOM::UpdateLayoutReason::PrintLayout);
    if (!document->has_committed_viewport_box())
        return {};

    document->update_highlight_states_if_needed(read);
    DOM::RustFFI::rust_html_publish_image_map_areas_if_needed(document.ptr(), document->render_host(), read);
    // Reading the epoch brings the visual context tree up to date, which the recording freezes.
    (void)Layout::RustFFI::render_state_visual_context_tree_structural_epoch(document->render_host(), read);
    // The recording draws the canvases as they are now, which the compositor has to have heard of.
    m_page.prepare_canvas_contexts_for_compositing();
    m_page.compositor_host().flush_canvas_2d_stream();

    auto* recording = Painting::record_printed_document(read, *document);
    if (!recording)
        return {};
    return adopt_ref(*new PrintedDocument(m_page, *recording, m_pages));
}

PrintedDocument::PrintedDocument(Page& page, Layout::RustFFI::PrintedDocument& recording, Vector<PrintedPage> pages)
    : m_page(page)
    , m_recording(recording)
    , m_pages(move(pages))
{
}

PrintedDocument::~PrintedDocument()
{
    Layout::RustFFI::render_state_printed_document_destroy(&m_recording);
}

void PrintedDocument::decode_images(Function<void()> on_done) const
{
    if (m_page && m_page->has_compositor_host())
        m_page->compositor_host().decode_images_of_printed_document(m_recording, move(on_done));
    else
        on_done();
}

RefPtr<Gfx::Bitmap> PrintedDocument::render_page(size_t index, double pixels_per_css_pixel) const
{
    if (!m_page || !m_page->has_compositor_host() || index >= m_pages.size() || !(pixels_per_css_pixel > 0))
        return {};
    auto const& page = m_pages[index];

    auto size = page.geometry.size.to_type<double>().scaled(pixels_per_css_pixel).to_rounded<int>();
    if (size.is_empty())
        return {};
    auto bitmap = Gfx::Bitmap::create_shareable(Gfx::BitmapFormat::BGRA8888, Gfx::AlphaType::Premultiplied, size);
    if (bitmap.is_error())
        return {};

    // FIXME: Turn the pages that @page rules give a page-orientation to as they ask.
    Layout::RustFFI::FfiPrintedPageRaster raster {
        .document_rect = page.document_rect,
        .page_area_origin = { page.geometry.margin_left, page.geometry.margin_top },
        .pixels_per_css_pixel = pixels_per_css_pixel,
        .paper_color = Gfx::Color::White,
    };
    if (!m_page->compositor_host().rasterize_printed_page(m_recording, raster, *bitmap.value()))
        return {};
    return bitmap.release_value();
}

Optional<ByteBuffer> PrintedDocument::print_to_pdf(ReadonlySpan<size_t> page_indices) const
{
    if (!m_page || !m_page->has_compositor_host() || page_indices.is_empty())
        return {};

    Vector<Layout::RustFFI::FfiPrintedPdfPage> pdf_pages;
    pdf_pages.ensure_capacity(page_indices.size());
    for (auto index : page_indices) {
        if (index >= m_pages.size())
            return {};
        auto const& page = m_pages[index];
        // FIXME: Turn the pages that @page rules give a page-orientation to as they ask.
        pdf_pages.unchecked_append({
            .document_rect = page.document_rect,
            .page_area_origin = { page.geometry.margin_left, page.geometry.margin_top },
            .paper_size = page.geometry.size,
            .paper_color = Gfx::Color::White,
        });
    }
    return m_page->compositor_host().print_to_pdf(m_recording, pdf_pages);
}

}
