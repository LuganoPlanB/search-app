#include "mmarco.hpp"
#include "llm_internal.hpp"
#include "models_internal.hpp"

namespace planb::llm::detail {

TokenBatch mmarco_batch(const XlmRTokenizer& tokenizer, std::string_view query,
                        std::span<const planb_llm_utf8> passages, std::stop_token stop) {
    check_stop(stop);
    const auto query_ids = tokenizer.encode(query, mmarco_query_tokens);
    const auto passage_limit = xlmr_max_tokens - 4 - query_ids.size();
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
    return pad_xlmr(encoded, false);
}

} // namespace planb::llm::detail
