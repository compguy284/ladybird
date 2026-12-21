/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/ByteBuffer.h>
#include <AK/Function.h>
#include <AK/Noncopyable.h>
#include <AK/Optional.h>
#include <AK/RefPtr.h>
#include <AK/Vector.h>
#include <AK/Weakable.h>
#include <LibGfx/Forward.h>
#include <LibWeb/Export.h>
#include <LibWeb/Forward.h>
#include <LibWebCommon/Page/PrintSettings.h>
#include <LibWebCommon/PixelUnits.h>

namespace Web {

class PrintedDocument;

// The opportunity to print the top-level document of a page that the user agent offers the user, while the page waits
// for them to accept or decline it. The user agent lays the document out for what the user chooses to print it on and
// asks for its pages, which are drawn from a recording of the document as it was laid out for that.
class WEB_API PrintSession : public Weakable<PrintSession> {
    AK_MAKE_NONCOPYABLE(PrintSession);
    AK_MAKE_NONMOVABLE(PrintSession);

public:
    explicit PrintSession(Page&);
    ~PrintSession();

    // Lays the document out for the settings and records it, as the generation of the settings that the user agent
    // numbers them by. Returns the sizes of the pages it prints on.
    Vector<CSSPixelSize> update(u64 generation, PrintSettings const&);

    // Draws the page at the index of the document as the settings of the generation lay it out, at the pixels per CSS
    // pixel given, once the images of the document are decoded. `on_rendered` gets null for settings that newer ones
    // replaced, or a page that is not there, and is not called once the session has ended.
    void render_page(u64 generation, size_t index, double pixels_per_css_pixel, ESCAPING Function<void(RefPtr<Gfx::Bitmap>)> on_rendered);

    // Prints the pages at the indices, in their order, into a PDF document, as the settings of the generation lay the
    // document out, once its images are decoded. `on_printed` gets nothing for settings that newer ones replaced, or a
    // page that is not there, and is not called once the session has ended.
    void print_to_pdf(u64 generation, Vector<size_t> page_indices, ESCAPING Function<void(Optional<ByteBuffer>)> on_printed);

private:
    // Calls `steps` once the images of the document are decoded, unless the session has ended by then.
    void when_images_are_decoded(ESCAPING Function<void()> steps);

    Page& m_page;
    u64 m_generation { 0 };
    RefPtr<PrintedDocument> m_document;
};

}
