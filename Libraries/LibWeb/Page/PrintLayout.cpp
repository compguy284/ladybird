/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibWeb/DOM/Document.h>
#include <LibWeb/HTML/LocalNavigable.h>
#include <LibWeb/Layout/ForcedReadScope.h>
#include <LibWeb/Layout/LayoutRustFFI.h>
#include <LibWeb/Page/Page.h>
#include <LibWeb/Page/PageState.h>
#include <LibWeb/Page/PrintLayout.h>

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

}
