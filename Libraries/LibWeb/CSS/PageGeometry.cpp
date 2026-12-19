/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibWeb/CSS/PageGeometry.h>
#include <LibWeb/DOM/Document.h>
#include <LibWeb/DOM/RustFFI.h>

namespace Web::CSS {

static_assert(to_underlying(PageOrientation::Upright) == DOM::RustFFI::PAGE_ORIENTATION_UPRIGHT);
static_assert(to_underlying(PageOrientation::RotateLeft) == DOM::RustFFI::PAGE_ORIENTATION_ROTATE_LEFT);
static_assert(to_underlying(PageOrientation::RotateRight) == DOM::RustFFI::PAGE_ORIENTATION_ROTATE_RIGHT);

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
    DOM::RustFFI::FfiPageGeometry geometry {
        .width = user_agent_geometry.size.width().to_double(),
        .height = user_agent_geometry.size.height().to_double(),
        .margin_top = user_agent_geometry.margin_top.to_double(),
        .margin_right = user_agent_geometry.margin_right.to_double(),
        .margin_bottom = user_agent_geometry.margin_bottom.to_double(),
        .margin_left = user_agent_geometry.margin_left.to_double(),
        .orientation = to_underlying(user_agent_geometry.orientation),
    };

    // NB: Lengths in the page context resolve as those of the root element do, which needs its style to be up to date.
    DOM::RustFFI::rust_css_resolve_page_geometry(&document, page_index, is_blank, &geometry);

    return {
        .size = { CSSPixels::nearest_value_for(geometry.width), CSSPixels::nearest_value_for(geometry.height) },
        .margin_top = CSSPixels::nearest_value_for(geometry.margin_top),
        .margin_right = CSSPixels::nearest_value_for(geometry.margin_right),
        .margin_bottom = CSSPixels::nearest_value_for(geometry.margin_bottom),
        .margin_left = CSSPixels::nearest_value_for(geometry.margin_left),
        .orientation = static_cast<PageOrientation>(geometry.orientation),
    };
}

}
