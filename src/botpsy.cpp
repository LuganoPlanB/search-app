// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "botpsy.hpp"
#include "llm_internal.hpp"

#include <llama.h>

#include <algorithm>
#include <array>
#include <memory>
#include <vector>

namespace planb::llm::detail {
namespace {

using Model = std::unique_ptr<llama_model, decltype(&llama_model_free)>;
using Context = std::unique_ptr<llama_context, decltype(&llama_free)>;
using Sampler = std::unique_ptr<llama_sampler, decltype(&llama_sampler_free)>;

struct Budget {
    std::chrono::steady_clock::time_point deadline;
    std::stop_token stop;

    bool ended() const {
        return stop.stop_requested() || std::chrono::steady_clock::now() >= deadline;
    }
};

std::string grammar_literal(std::string_view text) {
    std::string quoted = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\')
            quoted += '\\';
        quoted += c;
    }
    return quoted + '"';
}

void tokenize(const llama_vocab* vocab, std::string_view text, bool special, std::vector<llama_token>& out) {
    std::array<llama_token, botpsy_context_tokens> tokens{};
    const int32_t count = llama_tokenize(vocab, text.data(), static_cast<int32_t>(text.size()),
                                        tokens.data(), static_cast<int32_t>(tokens.size()), false, special);
    if (count < 0)
        throw InferenceError(PLANB_LLM_INFERENCE_ERROR);
    out.insert(out.end(), tokens.begin(), tokens.begin() + count);
}

} // namespace

struct BotPsy::State {
    Model model{nullptr, llama_model_free};
};

BotPsy::BotPsy(const std::filesystem::path& path, std::stop_token stop) {
    static const bool initialized = [] { llama_backend_init(); return true; }();
    (void)initialized;
    auto params = llama_model_default_params();
    params.n_gpu_layers = 0;
    params.progress_callback = [](float, void* data) {
        return !static_cast<const std::stop_token*>(data)->stop_requested();
    };
    params.progress_callback_user_data = &stop;
    auto state = std::make_unique<State>();
    const auto utf8 = path.u8string();
    state->model.reset(llama_model_load_from_file(reinterpret_cast<const char*>(utf8.c_str()), params));
    if (stop.stop_requested())
        throw InferenceError(PLANB_LLM_CANCELLED);
    if (!state->model)
        throw InferenceError(PLANB_LLM_INFERENCE_ERROR);
    state_ = state.release();
}

BotPsy::~BotPsy() { delete state_; }

std::string BotPsy::propose(std::string_view prompt, std::string_view expected,
                          std::chrono::steady_clock::time_point deadline, std::stop_token stop) const {
    constexpr int32_t output_tokens = 192;
    Budget budget{deadline, stop};
    if (budget.ended())
        return {};
    const auto* vocab = llama_model_get_vocab(state_->model.get());
    std::vector<llama_token> input;
    tokenize(vocab, "<|im_start|>system\nTranslate file searches in English, German, French or Italian "
                   "to read-only filters. Return a JSON object with a conditions array of field and value pairs. "
                   "Use extension without a dot and kind=file for a file type. A quoted folder is the exact under "
                   "value. For dates, use modified_from for since/seit/depuis/dal and modified_through for "
                   "through/bis/jusqu'au/fino al. Emit YYYY-MM-DD. Yesterday/gestern/hier/ieri is one day "
                   "before the supplied reference date. For example, on 2026-03-01, 'geändert seit gestern' "
                   "means modified_from=2026-02-28. If the search cannot be represented, return "
                   "{\"clarify\":true}.\n<|im_end|>\n<|im_start|>user\n",
             true, input);
    tokenize(vocab, prompt, false, input);
    tokenize(vocab, "<|im_end|>\n<|im_start|>assistant\n<think>\n\n</think>\n\n", true, input);
    if (input.size() + output_tokens > botpsy_context_tokens)
        throw InferenceError(PLANB_LLM_INFERENCE_ERROR);
    auto params = llama_context_default_params();
    params.n_ctx = botpsy_context_tokens;
    params.n_batch = 128;
    params.n_ubatch = 128;
    params.n_threads = 4;
    params.n_threads_batch = 4;
    params.offload_kqv = false;
    params.op_offload = false;
    params.no_perf = true;
    params.abort_callback = [](void* data) { return static_cast<const Budget*>(data)->ended(); };
    params.abort_callback_data = &budget;
    Context context(llama_init_from_model(state_->model.get(), params), llama_free);
    if (!context)
        throw InferenceError(PLANB_LLM_RESOURCE_ERROR);

    const std::string grammar = "root ::= " + grammar_literal(expected) + " | " + grammar_literal(botpsy_clarify);
    Sampler chain(llama_sampler_chain_init(llama_sampler_chain_default_params()), llama_sampler_free);
    Sampler guard(llama_sampler_init_grammar(vocab, grammar.c_str(), "root"), llama_sampler_free);
    Sampler greedy(llama_sampler_init_greedy(), llama_sampler_free);
    if (!chain || !guard || !greedy)
        throw InferenceError(PLANB_LLM_RESOURCE_ERROR);
    llama_sampler_chain_add(chain.get(), guard.release());
    llama_sampler_chain_add(chain.get(), greedy.release());
    const auto decode = [&](llama_token* data, int32_t count) {
        if (budget.ended())
            return false;
        const auto status = llama_decode(context.get(), llama_batch_get_one(data, count));
        if (budget.ended())
            return false;
        if (status != 0)
            throw InferenceError(PLANB_LLM_INFERENCE_ERROR);
        return true;
    };
    for (size_t offset = 0; offset < input.size();) {
        const auto count = std::min<size_t>(params.n_batch, input.size() - offset);
        if (!decode(input.data() + offset, static_cast<int32_t>(count)))
            return {};
        offset += count;
    }
    std::string output;
    const auto limit = std::max(expected.size(), botpsy_clarify.size());
    for (int32_t i = 0; i < output_tokens; ++i) {
        if (budget.ended())
            return {};
        auto token = llama_sampler_sample(chain.get(), context.get(), -1);
        if (budget.ended())
            return {};
        if (llama_vocab_is_eog(vocab, token))
            return output;
        std::array<char, 256> piece{};
        const int32_t count = llama_token_to_piece(vocab, token, piece.data(), piece.size(), 0, false);
        if (count <= 0 || output.size() + static_cast<size_t>(count) > limit)
            throw InferenceError(PLANB_LLM_INFERENCE_ERROR);
        output.append(piece.data(), static_cast<size_t>(count));
        if (!decode(&token, 1))
            return {};
    }
    throw InferenceError(PLANB_LLM_INFERENCE_ERROR);
}

} // namespace planb::llm::detail
