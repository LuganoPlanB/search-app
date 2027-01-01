// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <planb/llm.h>
#include <planb/models.hpp>

#include <algorithm>
#include <array>
#include <memory>
#include <span>

namespace planb::llm {

class InferenceError : public std::runtime_error {
public:
    explicit InferenceError(planb_llm_status status)
        : std::runtime_error(planb_llm_status_string(status)), status_(status) {}
    [[nodiscard]] planb_llm_status status() const noexcept { return status_; }

private:
    planb_llm_status status_;
};

namespace detail {

inline void check_inference(planb_llm_status status) {
    if (status != PLANB_LLM_OK)
        throw InferenceError(status);
}

inline auto make_cancel() {
    planb_llm_cancel* handle = nullptr;
    check_inference(planb_llm_cancel_create(&handle));
    return std::unique_ptr<planb_llm_cancel, decltype(&planb_llm_cancel_destroy)>(
        handle, planb_llm_cancel_destroy);
}

} // namespace detail

using Embedding = std::array<float, PLANB_LLM_EMBEDDING_DIMENSIONS>;

struct EmbeddingInput {
    std::string_view text;
    planb_llm_text_role role;
};

/* Obtain the manifest for explicit acquisition or import through models.hpp. */
[[nodiscard]] const ModelManifest& embedding_manifest(planb_llm_embedding_variant variant);
[[nodiscard]] const ModelManifest& reranking_manifest();
[[nodiscard]] const ModelManifest& experimental_reranking_manifest();

class Embedder {
public:
    Embedder(planb_llm_embedding_variant variant, const std::filesystem::path& runtime,
             const std::filesystem::path& model = {}, std::stop_token stop = {},
             const planb_llm_session_options* options = nullptr) {
        const auto runtime_utf8 = runtime.u8string();
        const auto model_utf8 = model.u8string();
        auto cancel = detail::make_cancel();
        const std::stop_callback callback(stop, [&] { planb_llm_cancel_request(cancel.get()); });
        planb_llm_embedder* handle = nullptr;
        detail::check_inference(planb_llm_embedder_open_with_options(variant,
            reinterpret_cast<const char*>(runtime_utf8.c_str()),
            model.empty() ? nullptr : reinterpret_cast<const char*>(model_utf8.c_str()),
            options, cancel.get(), &handle));
        handle_.reset(handle);
    }

    [[nodiscard]] planb_llm_provider_info info() const {
        planb_llm_provider_info result{};
        detail::check_inference(planb_llm_embedder_info(handle_.get(), &result));
        return result;
    }

    [[nodiscard]] planb_llm_selection selection() const {
        planb_llm_selection result{};
        detail::check_inference(planb_llm_embedder_selection(handle_.get(), &result));
        return result;
    }

    [[nodiscard]] std::vector<Embedding> embed(std::span<const EmbeddingInput> inputs,
                                               std::stop_token stop = {}) const {
        if (inputs.empty() || inputs.size() > PLANB_LLM_MAX_BATCH)
            throw InferenceError(PLANB_LLM_INVALID_ARGUMENT);
        std::array<planb_llm_text, PLANB_LLM_MAX_BATCH> text{};
        for (size_t i = 0; i < inputs.size(); ++i)
            text[i] = {inputs[i].text.data(), inputs[i].text.size(), inputs[i].role};
        auto cancel = detail::make_cancel();
        const std::stop_callback callback(stop, [&] { planb_llm_cancel_request(cancel.get()); });
        std::vector<float> output(inputs.size() * PLANB_LLM_EMBEDDING_DIMENSIONS);
        detail::check_inference(planb_llm_embed(handle_.get(), text.data(), inputs.size(),
            cancel.get(), output.data(), output.size()));
        std::vector<Embedding> result(inputs.size());
        for (size_t i = 0; i < inputs.size(); ++i) {
            const auto row = std::span(output).subspan(i * PLANB_LLM_EMBEDDING_DIMENSIONS,
                                                       PLANB_LLM_EMBEDDING_DIMENSIONS);
            std::ranges::copy(row, result[i].begin());
        }
        return result;
    }

private:
    std::unique_ptr<planb_llm_embedder, decltype(&planb_llm_embedder_destroy)> handle_{
        nullptr, planb_llm_embedder_destroy};
};

class Reranker {
public:
    Reranker(const std::filesystem::path& runtime, const std::filesystem::path& model = {},
             std::stop_token stop = {}, const planb_llm_session_options* options = nullptr) {
        const auto runtime_utf8 = runtime.u8string();
        const auto model_utf8 = model.u8string();
        auto cancel = detail::make_cancel();
        const std::stop_callback callback(stop, [&] { planb_llm_cancel_request(cancel.get()); });
        planb_llm_reranker* handle = nullptr;
        detail::check_inference(planb_llm_reranker_open_with_options(reinterpret_cast<const char*>(runtime_utf8.c_str()),
            model.empty() ? nullptr : reinterpret_cast<const char*>(model_utf8.c_str()), options, cancel.get(), &handle));
        handle_.reset(handle);
    }

    [[nodiscard]] planb_llm_provider_info info() const {
        planb_llm_provider_info result{};
        detail::check_inference(planb_llm_reranker_info(handle_.get(), &result));
        return result;
    }

    [[nodiscard]] planb_llm_selection selection() const {
        planb_llm_selection result{};
        detail::check_inference(planb_llm_reranker_selection(handle_.get(), &result));
        return result;
    }

    [[nodiscard]] std::vector<float> score(std::string_view query, std::span<const std::string_view> passages,
                                          std::stop_token stop = {}) const {
        if (passages.empty() || passages.size() > PLANB_LLM_MAX_BATCH)
            throw InferenceError(PLANB_LLM_INVALID_ARGUMENT);
        std::array<planb_llm_utf8, PLANB_LLM_MAX_BATCH> text{};
        for (size_t i = 0; i < passages.size(); ++i)
            text[i] = {passages[i].data(), passages[i].size()};
        auto cancel = detail::make_cancel();
        const std::stop_callback callback(stop, [&] { planb_llm_cancel_request(cancel.get()); });
        std::vector<float> output(passages.size());
        detail::check_inference(planb_llm_rerank(handle_.get(), {query.data(), query.size()},
            text.data(), passages.size(), cancel.get(), output.data(), output.size()));
        return output;
    }

private:
    std::unique_ptr<planb_llm_reranker, decltype(&planb_llm_reranker_destroy)> handle_{
        nullptr, planb_llm_reranker_destroy};
};

} // namespace planb::llm
