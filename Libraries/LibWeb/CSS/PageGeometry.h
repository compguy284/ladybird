/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <LibGC/HoldsNoCellEdges.h>
#include <LibWeb/Export.h>
#include <LibWeb/Forward.h>
#include <LibWebCommon/Page/PageSetup.h>
#include <LibWebCommon/PixelUnits.h>

namespace Web::CSS {

// What page selectors match against: a page's position in the document, and whether it is blank.
struct PageFacts {
    bool is_first { false };
    // Whether this is a left page, rather than a right one.
    bool is_left { false };
    bool is_blank { false };
};

// https://drafts.csswg.org/css-page-3/#page-model
// The size of a page box and its margins, which leave the page area that content is laid out in.
struct PageGeometry {
    CSSPixelSize page_size;
    CSSPixels margin_top;
    CSSPixels margin_right;
    CSSPixels margin_bottom;
    CSSPixels margin_left;

    CSSPixelRect page_area() const
    {
        return { margin_left, margin_top, page_size.width() - margin_left - margin_right, page_size.height() - margin_top - margin_bottom };
    }
};

// The page size and margins of the paper and margins the user set up for printing.
WEB_API PageGeometry page_geometry_from_page_setup(PageSetup const&);

// The page size and margins the user agent prints with until the user sets up the page: US Letter, with margins of 1cm.
WEB_API PageGeometry default_page_geometry();

// Resolves the geometry of a page of a document from its @page rules, starting from user_agent_geometry.
// NB: The document's media queries must be up to date, as its style is after an update.
WEB_API PageGeometry resolve_page_geometry(DOM::Document const&, PageFacts, PageGeometry const& user_agent_geometry);

}

GC_UNTRACED_CAPTURE(Web::CSS::PageGeometry);
