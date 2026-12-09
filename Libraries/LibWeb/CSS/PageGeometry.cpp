/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Vector.h>
#include <LibWeb/CSS/PageGeometry.h>
#include <LibWeb/CSS/StyleSheetState.h>
#include <LibWeb/DOM/Document.h>
#include <LibWeb/ValueParserRustFFI.h>

namespace Web::CSS {

PageGeometry page_geometry_from_page_setup(PageSetup const& setup)
{
    // At 96 CSS pixels to the inch, and 25.4 millimeters to the inch.
    auto pixels = [](double millimeters) { return CSSPixels::nearest_value_for(millimeters * 96.0 / 25.4); };
    return {
        .page_size = { pixels(setup.width), pixels(setup.height) },
        .margin_top = pixels(setup.margin_top),
        .margin_right = pixels(setup.margin_right),
        .margin_bottom = pixels(setup.margin_bottom),
        .margin_left = pixels(setup.margin_left),
    };
}

PageGeometry default_page_geometry()
{
    return page_geometry_from_page_setup(PageSetup::user_agent_default());
}

PageGeometry resolve_page_geometry(DOM::Document const& document, PageFacts facts, PageGeometry const& user_agent_geometry)
{
    Vector<Parser::ValueParserFFI::NativeStyleSheet const*> sheets;
    document.for_each_active_css_style_sheet([&](StyleSheetState& sheet) {
        sheets.append(sheet.native_sheet().handle());
    });

    Parser::ValueParserFFI::FfiPageGeometry user_agent {
        .width = user_agent_geometry.page_size.width().to_double(),
        .height = user_agent_geometry.page_size.height().to_double(),
        .margin_top = user_agent_geometry.margin_top.to_double(),
        .margin_right = user_agent_geometry.margin_right.to_double(),
        .margin_bottom = user_agent_geometry.margin_bottom.to_double(),
        .margin_left = user_agent_geometry.margin_left.to_double(),
    };
    Parser::ValueParserFFI::PageFacts page {
        .is_first = facts.is_first,
        .is_left = facts.is_left,
        .is_blank = facts.is_blank,
    };
    auto resolved = Parser::ValueParserFFI::rust_style_sheets_resolve_page_geometry(sheets.data(), sheets.size(), page, user_agent);

    auto pixels = [](double value) { return CSSPixels::nearest_value_for(max(value, 0.0)); };
    return {
        .page_size = { pixels(resolved.width), pixels(resolved.height) },
        .margin_top = pixels(resolved.margin_top),
        .margin_right = pixels(resolved.margin_right),
        .margin_bottom = pixels(resolved.margin_bottom),
        .margin_left = pixels(resolved.margin_left),
    };
}

}
