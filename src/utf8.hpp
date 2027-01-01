// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string_view>

namespace planb::text {

inline bool utf8_next(std::string_view text, size_t &offset, uint32_t &codepoint) noexcept {
    const auto first = static_cast<unsigned char>(text[offset++]);
    if (first < 0x80) {
        codepoint = first;
        return first != 0;
    }
    if (first < 0xc2 || first > 0xf4)
        return false;
    const size_t extra = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
    if (text.size() - offset < extra)
        return false;
    codepoint = first & (0x7f >> (extra + 1));
    for (size_t i = 0; i < extra; ++i) {
        const auto next = static_cast<unsigned char>(text[offset++]);
        if ((next & 0xc0) != 0x80)
            return false;
        codepoint = (codepoint << 6) | (next & 0x3f);
    }
    return (extra != 2 || codepoint >= 0x800) && (extra != 3 || codepoint >= 0x10000) &&
           (codepoint < 0xd800 || codepoint > 0xdfff) && codepoint <= 0x10ffff;
}

} // namespace planb::text
