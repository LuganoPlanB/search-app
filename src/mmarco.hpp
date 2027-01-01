// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "xlmr.hpp"

namespace planb::llm::detail {

inline constexpr size_t mmarco_query_tokens = 128;

[[nodiscard]] TokenBatch mmarco_batch(const XlmRTokenizer& tokenizer, std::string_view query,
                                      std::span<const planb_llm_utf8> passages, std::stop_token stop,
                                      size_t max_tokens = xlmr_max_tokens);

} // namespace planb::llm::detail
