// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace planb::content {

struct ContentHit {
    std::string url;
    std::string ipath;
    std::string mime_type;
    std::string title;
    std::string filename;
    std::string passage;
    uint32_t location = 0;
};

bool valid_utf8(std::string_view text) noexcept;
std::string literal_terms(std::string_view text);
bool parse_recoll_output(std::string_view output, uint32_t offset, uint32_t max_hits,
                         std::vector<ContentHit> &hits);

} // namespace planb::content
