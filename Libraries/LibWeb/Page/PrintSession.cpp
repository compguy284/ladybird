/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/StringBuilder.h>
#include <LibGfx/Bitmap.h>
#include <LibWeb/Page/Page.h>
#include <LibWeb/Page/PrintLayout.h>
#include <LibWeb/Page/PrintSession.h>

namespace Web {

PrintSession::PrintSession(Page& page)
    : m_page(page)
{
}

PrintSession::~PrintSession() = default;

Vector<CSSPixelSize> PrintSession::update(u64 generation, PrintSettings const& settings)
{
    m_generation = generation;
    m_document = nullptr;

    CSS::PageGeometry user_agent_geometry {
        .size = { CSSPixels::nearest_value_for(settings.paper_width), CSSPixels::nearest_value_for(settings.paper_height) },
        .margin_top = CSSPixels::nearest_value_for(settings.margin_top),
        .margin_right = CSSPixels::nearest_value_for(settings.margin_right),
        .margin_bottom = CSSPixels::nearest_value_for(settings.margin_bottom),
        .margin_left = CSSPixels::nearest_value_for(settings.margin_left),
    };
    // NB: The recording outlives the layout, so the document is presented on the screen again while the user looks at
    //     its pages.
    {
        PrintLayout print_layout { m_page, user_agent_geometry };
        m_document = print_layout.record();
    }

    Vector<CSSPixelSize> page_sizes;
    if (m_document) {
        for (auto const& page : m_document->pages())
            page_sizes.append(page.geometry.size);
    }
    StringBuilder event;
    event.appendff("update {}: {} page{}", generation, page_sizes.size(), page_sizes.size() == 1 ? "" : "s");
    for (auto const& size : page_sizes)
        event.appendff(" {}x{}", size.width(), size.height());
    m_page.note_print_session_event_for_testing(event.to_string_without_validation());
    return page_sizes;
}

void PrintSession::when_images_are_decoded(Function<void()> steps)
{
    if (!m_document) {
        steps();
        return;
    }
    m_document->decode_images([self = make_weak_ptr(), steps = move(steps)] {
        if (self)
            steps();
    });
}

void PrintSession::render_page(u64 generation, size_t index, double pixels_per_css_pixel, Function<void(RefPtr<Gfx::Bitmap>)> on_rendered)
{
    // NB: Newer settings can replace the document while its images are decoded.
    when_images_are_decoded([this, generation, index, pixels_per_css_pixel, on_rendered = move(on_rendered)] {
        if (generation != m_generation || !m_document) {
            on_rendered({});
            return;
        }
        auto bitmap = m_document->render_page(index, pixels_per_css_pixel);
        if (bitmap)
            m_page.note_print_session_event_for_testing(MUST(String::formatted("render {}: page {} at {}, {}x{}", generation, index, pixels_per_css_pixel, bitmap->width(), bitmap->height())));
        on_rendered(move(bitmap));
    });
}

void PrintSession::print_to_pdf(u64 generation, Vector<size_t> page_indices, Function<void(Optional<ByteBuffer>)> on_printed)
{
    when_images_are_decoded([this, generation, page_indices = move(page_indices), on_printed = move(on_printed)] {
        if (generation != m_generation || !m_document) {
            on_printed({});
            return;
        }
        auto pdf = m_document->print_to_pdf(page_indices);
        if (pdf.has_value())
            m_page.note_print_session_event_for_testing(MUST(String::formatted("print {}: {} page{} to PDF", generation, page_indices.size(), page_indices.size() == 1 ? "" : "s")));
        on_printed(move(pdf));
    });
}

}
