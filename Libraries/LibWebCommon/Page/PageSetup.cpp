/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Math.h>
#include <LibIPC/Decoder.h>
#include <LibIPC/Encoder.h>
#include <LibWebCommon/Page/PageSetup.h>

namespace Web {

bool PageSetup::is_valid() const
{
    // NB: Paper larger than a few meters is a mistake, and would lay a document out over a vast area.
    static constexpr double maximum_paper_extent = 10'000;

    auto is_length = [](double value) { return !isnan(value) && !isinf(value) && value >= 0; };
    if (!is_length(width) || !is_length(height) || !is_length(margin_top) || !is_length(margin_right) || !is_length(margin_bottom) || !is_length(margin_left))
        return false;
    if (width > maximum_paper_extent || height > maximum_paper_extent)
        return false;
    return margin_left + margin_right < width && margin_top + margin_bottom < height;
}

}

template<>
ErrorOr<void> IPC::encode(Encoder& encoder, Web::PageSetup const& setup)
{
    TRY(encoder.encode(setup.width));
    TRY(encoder.encode(setup.height));
    TRY(encoder.encode(setup.margin_top));
    TRY(encoder.encode(setup.margin_right));
    TRY(encoder.encode(setup.margin_bottom));
    TRY(encoder.encode(setup.margin_left));
    return {};
}

template<>
ErrorOr<Web::PageSetup> IPC::decode(Decoder& decoder)
{
    Web::PageSetup setup;
    setup.width = TRY(decoder.decode<double>());
    setup.height = TRY(decoder.decode<double>());
    setup.margin_top = TRY(decoder.decode<double>());
    setup.margin_right = TRY(decoder.decode<double>());
    setup.margin_bottom = TRY(decoder.decode<double>());
    setup.margin_left = TRY(decoder.decode<double>());
    if (!setup.is_valid())
        return Error::from_string_literal("Invalid page setup");
    return setup;
}
