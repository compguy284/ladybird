/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

namespace Web {

// What the user chose to print a document on. Lengths are in CSS pixels. Where the document's @page rules set the size
// or the margins of a page, those win.
struct PrintSettings {
    // NB: US Letter, with margins of half an inch.
    double paper_width { 816 };
    double paper_height { 1056 };
    double margin_top { 48 };
    double margin_right { 48 };
    double margin_bottom { 48 };
    double margin_left { 48 };

    bool operator==(PrintSettings const&) const = default;
};

}

#include <LibWebCommon/Page/PrintSettingsCodecs.h>
