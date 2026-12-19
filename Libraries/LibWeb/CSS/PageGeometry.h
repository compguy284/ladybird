/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Types.h>
#include <LibWeb/Export.h>
#include <LibWeb/Forward.h>
#include <LibWebCommon/PixelUnits.h>

namespace Web::CSS {

// How a page is turned as it is presented, which its page-orientation descriptor sets.
// https://drafts.csswg.org/css-page-3/#page-orientation-prop
enum class PageOrientation : u8 {
    Upright,
    RotateLeft,
    RotateRight,
};

// The size and margins of a page, and how it is turned as it is presented.
// https://drafts.csswg.org/css-page-3/#page-model
struct PageGeometry {
    // The size of the page box, the margins included.
    CSSPixelSize size;
    CSSPixels margin_top;
    CSSPixels margin_right;
    CSSPixels margin_bottom;
    CSSPixels margin_left;
    PageOrientation orientation { PageOrientation::Upright };

    // The page area, the part of the page box inside its margins that the document is laid out in, in the page box.
    CSSPixelRect page_area() const;

    bool operator==(PageGeometry const&) const = default;
};

// Resolves the geometry of the page at an index of a document, starting from 0, from the document's @page rules. What
// they leave to the user agent comes from the geometry given. The rules apply as the document's media queries were
// last evaluated, so the document is to be presented on print media first.
WEB_API PageGeometry resolve_page_geometry(DOM::Document const&, PageGeometry const& user_agent_geometry, size_t page_index, bool is_blank = false);

}
