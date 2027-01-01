// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "xlmr.hpp"

namespace planb::llm::detail {

inline constexpr size_t e5_max_tokens = xlmr_max_tokens;

class E5Tokenizer {
public:
    E5Tokenizer(const std::filesystem::path& path, const ModelFile& file, std::stop_token stop)
        : tokenizer_(path, file, stop) {}
    [[nodiscard]] TokenBatch batch(std::span<const planb_llm_text> texts, std::stop_token stop,
                                   size_t max_tokens = e5_max_tokens) const;

private:
    [[nodiscard]] std::vector<int64_t> encode(const planb_llm_text& text, size_t max_tokens) const;
    XlmRTokenizer tokenizer_;
};

void pool_e5(const TokenBatch& batch, std::span<const float> hidden, std::span<float> output,
             std::stop_token stop);

} // namespace planb::llm::detail
