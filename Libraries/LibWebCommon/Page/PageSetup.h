/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <LibIPC/Forward.h>
#include <LibWebCommon/Export.h>

namespace Web {

// The paper a document is printed on and the margins the user chose for it, in millimeters, as the page box and the
// margins that @page rules start from. The width and height are those of the paper as it is printed, so landscape
// paper is wider than it is tall.
struct PageSetup {
    double width { 0 };
    double height { 0 };
    double margin_top { 0 };
    double margin_right { 0 };
    double margin_bottom { 0 };
    double margin_left { 0 };

    // What the user agent prints on until the user says otherwise: US Letter, with margins of 1cm.
    static constexpr PageSetup user_agent_default()
    {
        return { .width = 215.9, .height = 279.4, .margin_top = 10, .margin_right = 10, .margin_bottom = 10, .margin_left = 10 };
    }

    // Whether the paper is of some size, and its margins leave a page area of some size on it.
    WEBCOMMON_API bool is_valid() const;

    bool operator==(PageSetup const&) const = default;
};

}

namespace IPC {

template<>
WEBCOMMON_API ErrorOr<void> encode(Encoder&, Web::PageSetup const&);

template<>
WEBCOMMON_API ErrorOr<Web::PageSetup> decode(Decoder&);

}
