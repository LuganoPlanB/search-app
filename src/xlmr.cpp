// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "xlmr.hpp"
#include "models_internal.hpp"
#include "utf8.hpp"

namespace planb::llm::detail {

XlmRTokenizer::XlmRTokenizer(const std::filesystem::path& path, const ModelFile& file, std::stop_token stop) {
    const auto bytes = read_verified_file(path, file, stop);
    const auto status = processor_.LoadFromSerializedProto(
        std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    if (!status.ok() || processor_.GetPieceSize() != 250000 || processor_.unk_id() != 0 ||
        processor_.bos_id() != 1 || processor_.eos_id() != 2)
        throw InferenceError(PLANB_LLM_INTEGRITY_ERROR);
}

std::vector<int64_t> XlmRTokenizer::encode(std::string_view text, size_t limit) const {
    for (size_t offset = 0; offset < text.size();) {
        uint32_t codepoint = 0;
        if (!planb::text::utf8_next(text, offset, codepoint))
            throw InferenceError(PLANB_LLM_INVALID_ARGUMENT);
    }
    std::vector<int> pieces;
    if (!processor_.Encode(text, &pieces).ok())
        throw InferenceError(PLANB_LLM_INFERENCE_ERROR);

    // XLM-R uses Fairseq IDs. SentencePiece's unknown is ID 3 in the graph.
    std::vector<int64_t> result;
    const auto content = std::span(pieces).first(std::min(pieces.size(), limit));
    result.reserve(content.size());
    for (const int piece : content)
        result.push_back(piece == 0 ? 3 : piece + 1);
    return result;
}

TokenBatch pad_xlmr(std::span<const std::vector<int64_t>> encoded, bool token_types, size_t minimum_width) {
    size_t width = minimum_width;
    for (const auto& row : encoded)
        width = std::max(width, row.size());
    const auto length = encoded.size() * width;
    TokenBatch batch{{static_cast<int64_t>(encoded.size()), static_cast<int64_t>(width)},
        std::vector<int64_t>(length, xlmr_pad), std::vector<int64_t>(length),
        std::vector<int64_t>(token_types ? length : 0)};
    for (size_t row = 0; row < encoded.size(); ++row) {
        std::ranges::copy(encoded[row], batch.ids.data() + row * width);
        std::fill_n(batch.mask.data() + row * width, encoded[row].size(), 1);
    }
    return batch;
}

} // namespace planb::llm::detail
