/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Types.h>

namespace Web::CSS {

// https://drafts.csswg.org/mediaqueries-5/#media-types
// The media type a page's documents are rendered for: the screen they show on, or the pages they print to.
enum class MediaType : u8 {
    Screen,
    Print,
};

}
