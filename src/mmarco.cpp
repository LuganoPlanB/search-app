// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "mmarco.hpp"
#include "llm_internal.hpp"
#include "models_internal.hpp"

#include <algorithm>

namespace planb::llm::detail {

TokenBatch mmarco_batch(const XlmRTokenizer& tokenizer, std::string_view query,
                        std::span<const planb_llm_utf8> passages, std::stop_token stop, size_t max_tokens) {
    check_stop(stop);
    // At width 128 reserve room for passage content even for a long query.
    const auto query_ids = tokenizer.encode(query, std::min(mmarco_query_tokens, max_tokens / 2));
    const auto passage_limit = max_tokens - 4 - query_ids.size();
    std::vector<std::vector<int64_t>> encoded;
    encoded.reserve(passages.size());
    for (const auto& passage : passages) {
        check_stop(stop);
        const auto passage_ids = tokenizer.encode(utf8_view(passage), passage_limit);

        // XLM-R pairs use a doubled separator between the two segments.
        auto& row = encoded.emplace_back();
        row.reserve(query_ids.size() + passage_ids.size() + 4);
        row.push_back(xlmr_bos);
        row.insert(row.end(), query_ids.begin(), query_ids.end());
        row.push_back(xlmr_eos);
        row.push_back(xlmr_eos);
        row.insert(row.end(), passage_ids.begin(), passage_ids.end());
        row.push_back(xlmr_eos);
    }
    return pad_xlmr(encoded, false, max_tokens == xlmr_max_tokens ? 0 : max_tokens);
}

} // namespace planb::llm::detail
