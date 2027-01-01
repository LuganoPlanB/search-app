// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "ort_cpu.hpp"

#include <sentencepiece_processor.h>

namespace planb::llm::detail {

inline constexpr int64_t xlmr_bos = 0;
inline constexpr int64_t xlmr_pad = 1;
inline constexpr int64_t xlmr_eos = 2;
inline constexpr size_t xlmr_max_tokens = 512;

class XlmRTokenizer {
public:
    XlmRTokenizer(const std::filesystem::path& path, const ModelFile& file, std::stop_token stop);
    [[nodiscard]] std::vector<int64_t> encode(std::string_view text, size_t limit) const;

private:
    sentencepiece::SentencePieceProcessor processor_;
};

[[nodiscard]] TokenBatch pad_xlmr(std::span<const std::vector<int64_t>> encoded, bool token_types,
                                  size_t minimum_width = 0);

} // namespace planb::llm::detail
