/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <LibGfx/DecodedImageFrame.h>
#include <LibWebCommon/PixelUnits.h>

namespace Web::Painting {

enum class ElementRasterContent : u8 {
    // What the box renders.
    Rendering,
    // The drag image of a dragged selection: what the box renders in its foreground, without the highlight of the
    // selection, and none of its backgrounds, borders, outlines, or overlays.
    SelectionDragImage,
};

struct DragImageOverlay {
    Gfx::DecodedImageFrame frame;
    CSSPixelRect rect;

    bool operator==(DragImageOverlay const& other) const { return frame.id() == other.frame.id() && rect == other.rect; }
};

}
