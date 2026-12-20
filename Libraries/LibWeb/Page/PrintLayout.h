/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Noncopyable.h>
#include <AK/Vector.h>
#include <LibGC/Root.h>
#include <LibWeb/CSS/MediaType.h>
#include <LibWeb/CSS/PageGeometry.h>
#include <LibWeb/Export.h>
#include <LibWeb/Forward.h>

namespace Web {

// A page of a printed document.
struct PrintedPage {
    CSS::PageGeometry geometry;
    // The part of the laid-out document that the page shows in its page area, in the document's CSS pixels.
    CSSPixelRect document_rect;
};

// Lays the top-level document of a page out for print media and across the pages it prints on, for as long as it
// lives. The page goes back to the media type it had, and its document to its viewport, once it is destroyed.
//
// Layout fragments the document across pages as tall as their page areas, one under another, so each page shows the
// part of the document as tall as its page area that starts where the one before it ends.
class WEB_API PrintLayout {
    AK_MAKE_NONCOPYABLE(PrintLayout);
    AK_MAKE_NONMOVABLE(PrintLayout);

public:
    // The geometry given is that of the paper and margins the user agent prints on, where the @page rules of the
    // document leave them be.
    PrintLayout(Page&, CSS::PageGeometry const& user_agent_geometry);
    ~PrintLayout();

    Vector<PrintedPage> const& pages() const { return m_pages; }
    // The size of the page area that the document is laid out in, its initial containing block.
    CSSPixelSize page_area_size() const { return m_page_area_size; }

private:
    Page& m_page;
    GC::Root<HTML::LocalNavigable> m_navigable;
    CSS::MediaType m_media_type_before_printing;
    CSSPixelSize m_page_area_size;
    Vector<PrintedPage> m_pages;
};

}
