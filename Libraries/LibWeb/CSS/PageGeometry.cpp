/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibWeb/CSS/ComputedValues.h>
#include <LibWeb/CSS/Length.h>
#include <LibWeb/CSS/PageGeometry.h>
#include <LibWeb/CSS/StyleScope.h>
#include <LibWeb/CSS/StyleSheetState.h>
#include <LibWeb/DOM/Document.h>
#include <LibWeb/DOM/Element.h>
#include <LibWeb/ValueParserRustFFI.h>

namespace Web::CSS {

static_assert(to_underlying(PageOrientation::Upright) == Parser::ValueParserFFI::PAGE_ORIENTATION_UPRIGHT);
static_assert(to_underlying(PageOrientation::RotateLeft) == Parser::ValueParserFFI::PAGE_ORIENTATION_ROTATE_LEFT);
static_assert(to_underlying(PageOrientation::RotateRight) == Parser::ValueParserFFI::PAGE_ORIENTATION_ROTATE_RIGHT);

CSSPixelRect PageGeometry::page_area() const
{
    return {
        margin_left,
        margin_top,
        max(CSSPixels(0), size.width() - margin_left - margin_right),
        max(CSSPixels(0), size.height() - margin_top - margin_bottom),
    };
}

PageGeometry resolve_page_geometry(DOM::Document const& document, PageGeometry const& user_agent_geometry, size_t page_index, bool is_blank)
{
    Vector<Parser::ValueParserFFI::NativeStyleSheet const*> sheets;
    document.style_scope().for_each_active_css_style_sheet([&](StyleSheetState& sheet) {
        sheets.append(sheet.native_sheet().handle());
    });

    // https://drafts.csswg.org/css-page-3/#progression
    // The first page of a document whose root element is right-to-left is a left page.
    // FIXME: Also progress through the pages of a document whose root element is written vertically.
    bool first_page_is_left = false;
    if (auto const* root = document.document_element()) {
        if (auto style = root->computed_style())
            first_page_is_left = style->direction() == Direction::Rtl;
    }

    Parser::ValueParserFFI::FfiPageContext page {
        .index = page_index,
        .first_page_is_left = first_page_is_left,
        .is_blank = is_blank,
    };
    Parser::ValueParserFFI::FfiPageGeometry user_agent {
        .width = user_agent_geometry.size.width().to_double(),
        .height = user_agent_geometry.size.height().to_double(),
        .margin_top = user_agent_geometry.margin_top.to_double(),
        .margin_right = user_agent_geometry.margin_right.to_double(),
        .margin_bottom = user_agent_geometry.margin_bottom.to_double(),
        .margin_left = user_agent_geometry.margin_left.to_double(),
        .orientation = to_underlying(user_agent_geometry.orientation),
    };

    // NB: Lengths in the page context resolve as those of the root element do, which needs its style to be up to date.
    DOM::Element const* root_element = document.window() ? document.document_element() : nullptr;
    Parser::ValueParserFFI::FfiPageGeometry result {};
    Parser::ValueParserFFI::rust_css_resolve_page_geometry(sheets.data(), sheets.size(), &page, &user_agent, root_element, &result);

    return {
        .size = { CSSPixels::nearest_value_for(result.width), CSSPixels::nearest_value_for(result.height) },
        .margin_top = CSSPixels::nearest_value_for(result.margin_top),
        .margin_right = CSSPixels::nearest_value_for(result.margin_right),
        .margin_bottom = CSSPixels::nearest_value_for(result.margin_bottom),
        .margin_left = CSSPixels::nearest_value_for(result.margin_left),
        .orientation = static_cast<PageOrientation>(result.orientation),
    };
}

}
