// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <planb/predicates.h>

#include <optional>
#include <string>
#include <string_view>

namespace planb::hybrid {

struct PredicateFilters {
    std::u16string extension;
    uint32_t kind = 0;
    std::u16string under;
    std::optional<int64_t> from;
    std::optional<int64_t> through;
};

std::u16string predicate_utf16(std::string_view text);

} // namespace planb::hybrid

struct planb_search_predicates {
    planb::hybrid::PredicateFilters filters;
    std::string interpreted;
    std::string literal;
    uint32_t disposition = PLANB_SEARCH_PREDICATE_READY;
    uint32_t reason = 0;
    uint32_t condition = UINT32_MAX;
};
