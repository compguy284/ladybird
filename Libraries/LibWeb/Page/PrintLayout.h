/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/ByteBuffer.h>
#include <AK/Noncopyable.h>
#include <AK/Optional.h>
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
    // The part of the document that the page shows in its page area, in the document's CSS pixels.
    CSSPixelRect document_rect;
};

// Lays the top-level document of a page out for print media and splits it into the pages it prints to, for as long as
// it lives. The page goes back to the media type and the viewport size it had once it is destroyed.
// Layout fragments the document across pages as tall as the viewport it lays it out in, one below the other, so each
// page shows the part of the document as tall as a page that starts where the one before it ends.
class WEB_API PrintLayout {
    AK_MAKE_NONCOPYABLE(PrintLayout);
    AK_MAKE_NONMOVABLE(PrintLayout);

public:
    PrintLayout(Page&, CSS::PageGeometry const& user_agent_geometry);
    ~PrintLayout();

    Vector<PrintedPage> const& pages() const { return m_pages; }

    // The bytes of a PDF document of the pages, which the compositor draws, or none if it could not.
    Optional<ByteBuffer> render_to_pdf(StringView title);
    // The size of the initial containing block the document is laid out in for printing.
    CSSPixelSize layout_viewport_size() const { return m_layout_viewport_size; }

private:
    Page& m_page;
    GC::Root<HTML::LocalNavigable> m_navigable;
    CSS::MediaType m_media_type_before_printing;
    CSSPixelSize m_layout_viewport_size;
    Vector<PrintedPage> m_pages;
};

}
