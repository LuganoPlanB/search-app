// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "e5.hpp"
#include "llm_internal.hpp"
#include "models_internal.hpp"

#include <cmath>

namespace planb::llm::detail {

std::vector<int64_t> E5Tokenizer::encode(const planb_llm_text& text, size_t max_tokens) const {
    std::string prefixed = text.role == PLANB_LLM_QUERY ? "query: " : "passage: ";
    prefixed.append(utf8_view({text.utf8, text.bytes}));
    const auto pieces = tokenizer_.encode(prefixed, max_tokens - 2);
    std::vector<int64_t> result;
    result.reserve(pieces.size() + 2);
    result.push_back(xlmr_bos);
    result.insert(result.end(), pieces.begin(), pieces.end());
    result.push_back(xlmr_eos);
    return result;
}

TokenBatch E5Tokenizer::batch(std::span<const planb_llm_text> texts, std::stop_token stop,
                             size_t max_tokens) const {
    std::vector<std::vector<int64_t>> encoded;
    encoded.reserve(texts.size());
    for (const auto& text : texts) {
        check_stop(stop);
        encoded.push_back(encode(text, max_tokens));
    }
    return pad_xlmr(encoded, true, max_tokens == e5_max_tokens ? 0 : max_tokens);
}

void pool_e5(const TokenBatch& batch, std::span<const float> hidden, std::span<float> output,
             std::stop_token stop) {
    const auto width = static_cast<size_t>(batch.shape[1]);
    constexpr size_t dimensions = PLANB_LLM_EMBEDDING_DIMENSIONS;
    for (size_t row = 0; row < static_cast<size_t>(batch.shape[0]); ++row) {
        check_stop(stop);
        std::array<double, dimensions> sum{};
        size_t active = 0;
        for (size_t col = 0; col < width; ++col) {
            const auto token = row * width + col;
            if (!batch.mask[token])
                continue;
            ++active;
            for (size_t d = 0; d < dimensions; ++d)
                sum[d] += hidden[token * dimensions + d];
        }
        if (active == 0)
            throw InferenceError(PLANB_LLM_INFERENCE_ERROR);
        double squared = 0;
        for (double& value : sum) {
            value /= static_cast<double>(active);
            squared += value * value;
        }
        if (!std::isfinite(squared) || squared <= 0.0)
            throw InferenceError(PLANB_LLM_INFERENCE_ERROR);
        const auto norm = std::sqrt(squared);
        for (size_t d = 0; d < dimensions; ++d)
            output[row * dimensions + d] = static_cast<float>(sum[d] / norm);
    }
}

} // namespace planb::llm::detail
