// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "llm_internal.hpp"
#include "models_internal.hpp"

#ifdef PLANB_LLM_ONNX_CPU
#include "mmarco.hpp"
#include "ort_runtime_pin.hpp"
#ifdef PLANB_LLM_OPENVINO
#include "openvino_session.hpp"
#endif

#include <cmath>
#endif

namespace planb::llm {

const ModelManifest& reranking_manifest() {
    static const ModelManifest manifest{"cross-encoder/mmarco-mMiniLMv2-L12-H384-v1",
        "1427fd652930e4ba29e8149678df786c240d8825",
        {{"onnx/model_qint8_arm64.onnx", 118620017, "1825907d6c1a9001ff78124780bbde20a614a8c3df3b63409cf3c72c6fe5c8b4"},
         detail::xlmr_model_file()},
        "mMARCO mMiniLMv2 L12 H384 v1 by the Sentence Transformers Cross-Encoders project. "
        "The repository declares Apache-2.0: https://huggingface.co/cross-encoder/mmarco-mMiniLMv2-L12-H384-v1. "
        "License text: https://www.apache.org/licenses/LICENSE-2.0."};
    return manifest;
}

const ModelManifest& experimental_reranking_manifest() {
    const auto& base = reranking_manifest();
    static const ModelManifest manifest{base.repository, base.revision,
        {{"onnx/model.onnx", 470883696, "3e9a03ed1e966f7c5288dd4230e3d6a9bf5e3a170a06f1f4241c5bca12c6487c"},
         detail::xlmr_model_file()}, base.notice};
    return manifest;
}

} // namespace planb::llm

struct planb_llm_reranker {
#ifdef PLANB_LLM_ONNX_CPU
    planb_llm_reranker(const std::filesystem::path& runtime, const planb::llm::ModelManifest& manifest,
                      const planb::llm::ResolvedModel& resolved, const planb_llm_session_options* options,
                      std::stop_token stop)
        : tokenizer(resolved.files[1], manifest.files[1], stop),
          revision(manifest.revision),
          signature("planb-mmarco:v1;weights=" + manifest.files[0].sha256 +
                    ";tokenizer=" + manifest.files[1].sha256 +
                    ";spm=0.2.1") {
        using namespace planb::llm::detail;
#ifdef PLANB_LLM_OPENVINO
        if (direct_openvino(options)) {
            openvino = std::make_unique<OpenVinoSession>(runtime, resolved.files[0], manifest.files[0],
                                                        options->mode, false, stop);
            signature += std::string(";openvino=") + openvino_version +
                (options->mode == PLANB_LLM_OPENVINO_NPU ? ";device=NPU" : ";device=GPU") +
                ";width=128;batch=1;query-tokens=64";
        } else
#endif
        {
            ort = std::make_unique<OrtCpuSession>(runtime, resolved.files[0], manifest.files[0], options, stop);
            signature += std::string(";ort=") + ort_runtime_version;
        }
        signature += ";preprocessing=mmarco-xlm-r-pair-v1;output=f32[batch,1];semantics=descending-logits";
    }

    planb::llm::detail::XlmRTokenizer tokenizer;
    std::unique_ptr<planb::llm::detail::OrtCpuSession> ort;
#ifdef PLANB_LLM_OPENVINO
    std::unique_ptr<planb::llm::detail::OpenVinoSession> openvino;
#endif
    std::string revision;
    std::string signature;
#endif
};

planb_llm_status planb_llm_reranker_open(const char* runtime_path, const char* model_directory,
                                       const planb_llm_cancel* cancel, planb_llm_reranker** result) {
    return planb_llm_reranker_open_with_options(runtime_path, model_directory, nullptr, cancel, result);
}

planb_llm_status planb_llm_reranker_open_with_options(const char* runtime_path, const char* model_directory,
    const planb_llm_session_options* options, const planb_llm_cancel* cancel, planb_llm_reranker** result) {
    using namespace planb::llm;
    if (!result)
        return PLANB_LLM_INVALID_ARGUMENT;
    *result = nullptr;
    if (!runtime_path || !*runtime_path || (model_directory && !*model_directory) ||
        !detail::valid_session_options(options))
        return PLANB_LLM_INVALID_ARGUMENT;
    const bool direct = detail::direct_openvino(options);
    if (direct && !model_directory)
        return PLANB_LLM_INVALID_ARGUMENT;
    const auto stop = detail::stop_token(cancel);
    if (stop.stop_requested())
        return PLANB_LLM_CANCELLED;
#ifndef PLANB_LLM_OPENVINO
    if (direct)
        return PLANB_LLM_PROVIDER_UNAVAILABLE;
#endif
#ifdef PLANB_LLM_ONNX_CPU
    return detail::inference_status([&] {
        const auto runtime = detail::utf8_path(runtime_path);
        if (!runtime.is_absolute())
            throw InferenceError(PLANB_LLM_INVALID_ARGUMENT);
        const auto model = model_directory ? detail::utf8_path(model_directory) : std::filesystem::path{};
        const auto& manifest = direct ? experimental_reranking_manifest() : reranking_manifest();
        const auto resolved = resolve_model(manifest, model_storage(), model, stop);
        auto handle = std::make_unique<planb_llm_reranker>(runtime, manifest, resolved, options, stop);
        detail::check_stop(stop);
        *result = handle.release();
    });
#else
    return PLANB_LLM_PROVIDER_UNAVAILABLE;
#endif
}

void planb_llm_reranker_destroy(planb_llm_reranker* reranker) {
    delete reranker;
}

planb_llm_status planb_llm_reranker_info(const planb_llm_reranker* reranker, planb_llm_provider_info* result) {
    if (!reranker || !result)
        return PLANB_LLM_INVALID_ARGUMENT;
#ifdef PLANB_LLM_ONNX_CPU
#ifdef PLANB_LLM_OPENVINO
    if (reranker->openvino) {
        *result = {reranker->openvino->provider(), planb::llm::detail::openvino_version, reranker->revision.c_str(),
            reranker->signature.c_str(), planb::llm::detail::openvino_tokens, 1};
        return PLANB_LLM_OK;
    }
#endif
    *result = {reranker->ort->provider(), planb::llm::detail::ort_runtime_version, reranker->revision.c_str(),
        reranker->signature.c_str(), planb::llm::detail::xlmr_max_tokens, 1};
    return PLANB_LLM_OK;
#else
    return PLANB_LLM_PROVIDER_UNAVAILABLE;
#endif
}

planb_llm_status planb_llm_reranker_selection(const planb_llm_reranker* reranker, planb_llm_selection* result) {
    if (!reranker || !result)
        return PLANB_LLM_INVALID_ARGUMENT;
#ifdef PLANB_LLM_ONNX_CPU
#ifdef PLANB_LLM_OPENVINO
    if (reranker->openvino) {
        *result = reranker->openvino->selection();
        return PLANB_LLM_OK;
    }
#endif
    *result = reranker->ort->selection();
    return PLANB_LLM_OK;
#else
    return PLANB_LLM_PROVIDER_UNAVAILABLE;
#endif
}

planb_llm_status planb_llm_rerank(const planb_llm_reranker* reranker, planb_llm_utf8 query,
                                 const planb_llm_utf8* passages, size_t count,
                                 const planb_llm_cancel* cancel, float* logits, size_t logits_count) {
    using namespace planb::llm;
    if (!reranker || !passages || count == 0 || count > PLANB_LLM_MAX_BATCH || !logits ||
        logits_count < count || !detail::valid_utf8_buffer(query))
        return PLANB_LLM_INVALID_ARGUMENT;
    const std::span input(passages, count);
    if (!std::ranges::all_of(input, detail::valid_utf8_buffer))
        return PLANB_LLM_INVALID_ARGUMENT;
    const auto stop = detail::stop_token(cancel);
    if (stop.stop_requested())
        return PLANB_LLM_CANCELLED;
#ifdef PLANB_LLM_ONNX_CPU
    return detail::inference_status([&] {
        const auto copy_logits = [&](std::span<const float> result) {
            if (!std::ranges::all_of(result, [](float logit) { return std::isfinite(logit); }))
                throw InferenceError(PLANB_LLM_INFERENCE_ERROR);
            detail::check_stop(stop);
            std::ranges::copy(result, logits);
        };
#ifdef PLANB_LLM_OPENVINO
        if (reranker->openvino) {
            const auto tokens = detail::mmarco_batch(reranker->tokenizer, detail::utf8_view(query), input, stop,
                                                    detail::openvino_tokens);
            std::vector<float> result(count);
            for (size_t i = 0; i < count; ++i)
                result[i] = reranker->openvino->run(tokens, i, stop).front();
            copy_logits(result);
            return;
        }
#endif
        auto tokens = detail::mmarco_batch(reranker->tokenizer, detail::utf8_view(query), input, stop);
        const auto prediction = reranker->ort->run(tokens, "logits", stop);
        const std::array<int64_t, 2> shape{tokens.shape[0], 1};
        copy_logits(reranker->ort->output(*prediction, shape));
    });
#else
    return PLANB_LLM_PROVIDER_UNAVAILABLE;
#endif
}
