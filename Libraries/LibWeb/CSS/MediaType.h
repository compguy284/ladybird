/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Types.h>

namespace Web::CSS {

// The media types a document can be presented on.
// https://drafts.csswg.org/mediaqueries-5/#media-types
enum class MediaType : u8 {
    Screen,
    Print,
};

}
