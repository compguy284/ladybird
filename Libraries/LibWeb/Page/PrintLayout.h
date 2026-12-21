/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/ByteBuffer.h>
#include <AK/Function.h>
#include <AK/Noncopyable.h>
#include <AK/RefCounted.h>
#include <AK/RefPtr.h>
#include <AK/Vector.h>
#include <LibGC/Root.h>
#include <LibGC/Weak.h>
#include <LibGfx/Forward.h>
#include <LibWeb/CSS/MediaType.h>
#include <LibWeb/CSS/PageGeometry.h>
#include <LibWeb/Export.h>
#include <LibWeb/Forward.h>

namespace Web::Layout::RustFFI {

struct PrintedDocument;

}

namespace Web {

// A page of a printed document.
struct PrintedPage {
    CSS::PageGeometry geometry;
    // The part of the laid-out document that the page shows in its page area, in the document's CSS pixels.
    CSSPixelRect document_rect;
};

// A recording of the whole of a document as it was laid out for printing, which outlives the layout and draws the pages
// it printed on.
class WEB_API PrintedDocument : public RefCounted<PrintedDocument> {
public:
    ~PrintedDocument();

    Vector<PrintedPage> const& pages() const { return m_pages; }

    // Has the images that the document shows decoded, and calls `on_done` once they are, or cannot be, which may be within
    // the call. Those that are not decoded are left out of what is drawn, and their pixels are only kept for a while, so
    // this comes before each drawing.
    void decode_images(ESCAPING Function<void()> on_done) const;

    // Draws the page at the index on white paper into a bitmap as big as the page, at the pixels per CSS pixel given.
    // Returns null if the compositor drew nothing.
    RefPtr<Gfx::Bitmap> render_page(size_t index, double pixels_per_css_pixel) const;
    // Draws the pages at the indices, in the order given, on white paper into a PDF document. Returns none if there are
    // no such pages, or if the compositor made no document.
    Optional<ByteBuffer> print_to_pdf(ReadonlySpan<size_t> page_indices) const;

private:
    friend class PrintLayout;
    PrintedDocument(Page&, Layout::RustFFI::PrintedDocument&, Vector<PrintedPage>);

    GC::Weak<Page> m_page;
    Layout::RustFFI::PrintedDocument& m_recording;
    Vector<PrintedPage> m_pages;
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

    // Records the document as it is laid out for printing. Returns null if it has nothing to record.
    RefPtr<PrintedDocument> record() const;

private:
    Page& m_page;
    GC::Root<HTML::LocalNavigable> m_navigable;
    CSS::MediaType m_media_type_before_printing;
    CSSPixelSize m_page_area_size;
    Vector<PrintedPage> m_pages;
};

}
