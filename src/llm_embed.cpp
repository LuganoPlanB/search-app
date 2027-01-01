// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "llm_internal.hpp"
#include "models_internal.hpp"

#ifdef PLANB_LLM_ONNX_CPU
#include "e5.hpp"
#include "ort_runtime_pin.hpp"
#ifdef PLANB_LLM_OPENVINO
#include "openvino_session.hpp"
#endif
#endif

namespace {

constexpr char int8_hash[] = "f80102d3f2a1229f387d3c81909990d8945513e347b0eab049f7de3c6f98c193";
constexpr char fp32_hash[] = "ca456c06b3a9505ddfd9131408916dd79290368331e7d76bb621f1cba6bc8665";
constexpr char int8_revision[] = "761b726dd34fb83930e26aab4e9ac3899aa1fa78";
constexpr char fp32_revision[] = "614241f622f53c4eeff9890bdc4f31cfecc418b3";
constexpr char model_notice[] = "multilingual-e5-small by Liang Wang, Nan Yang, Xiaolong Huang, "
    "Linjun Yang, Rangan Majumder and Furu Wei. The upstream model card declares MIT: "
    "https://huggingface.co/intfloat/multilingual-e5-small. Technical report: arXiv:2402.05672.";

} // namespace

namespace planb::llm {

const ModelManifest& embedding_manifest(planb_llm_embedding_variant variant) {
    switch (variant) {
    case PLANB_LLM_E5_INT8: {
        static const ModelManifest manifest{"Xenova/multilingual-e5-small", int8_revision,
            {{"onnx/model_quantized.onnx", 118308185, int8_hash}, detail::xlmr_model_file()},
            std::string(model_notice) + " ONNX dynamic INT8 conversion by Xenova."};
        return manifest;
    }
    case PLANB_LLM_E5_FP32: {
        static const ModelManifest manifest{"intfloat/multilingual-e5-small", fp32_revision,
            {{"onnx/model.onnx", 470268510, fp32_hash}, detail::xlmr_model_file()}, model_notice};
        return manifest;
    }
    case PLANB_LLM_E5_FP16: {
        static const ModelManifest manifest{"Xenova/multilingual-e5-small", int8_revision,
            {{"onnx/model_fp16.onnx", 235336732, "0e0fe349c99ea21c6f3aa273af21f7fb753c1e1174ef1647032029c2be3251c3"},
             detail::xlmr_model_file()}, std::string(model_notice) + " ONNX FP16 conversion by Xenova."};
        return manifest;
    }
    }
    throw InferenceError(PLANB_LLM_INVALID_ARGUMENT);
}

} // namespace planb::llm

struct planb_llm_embedder {
#ifdef PLANB_LLM_ONNX_CPU
    planb_llm_embedder(const std::filesystem::path& runtime, const planb::llm::ModelManifest& manifest,
                       const planb::llm::ResolvedModel& resolved, const planb_llm_session_options* options,
                       std::stop_token stop)
        : tokenizer(resolved.files[1], manifest.files[1], stop),
          revision(manifest.revision),
          signature("planb-e5:v1;weights=" + manifest.files[0].sha256 +
                    ";tokenizer=" + manifest.files[1].sha256 +
                    ";spm=0.2.1") {
        using namespace planb::llm::detail;
#ifdef PLANB_LLM_OPENVINO
        if (direct_openvino(options)) {
            openvino = std::make_unique<OpenVinoSession>(runtime, resolved.files[0], manifest.files[0],
                                                        options->mode, true, stop);
            signature += std::string(";openvino=") + openvino_version +
                (options->mode == PLANB_LLM_OPENVINO_NPU ? ";device=NPU" : ";device=GPU") +
                ";width=128;batch=1";
        } else
#endif
        {
            ort = std::make_unique<OrtCpuSession>(runtime, resolved.files[0], manifest.files[0], options, stop);
            signature += std::string(";ort=") + ort_runtime_version;
        }
        signature += ";preprocessing=e5-xlm-r-v1;output=f32[batch,384]";
    }

    planb::llm::detail::E5Tokenizer tokenizer;
    std::unique_ptr<planb::llm::detail::OrtCpuSession> ort;
#ifdef PLANB_LLM_OPENVINO
    std::unique_ptr<planb::llm::detail::OpenVinoSession> openvino;
#endif
    std::string revision;
    std::string signature;
#endif
};

namespace {

using planb::llm::detail::inference_status;
using planb::llm::detail::stop_token;

} // namespace

const char* planb_llm_status_string(planb_llm_status status) {
    switch (status) {
    case PLANB_LLM_OK: return "Success.";
    case PLANB_LLM_INVALID_ARGUMENT: return "Invalid inference argument.";
    case PLANB_LLM_CANCELLED: return "Inference cancelled.";
    case PLANB_LLM_MODEL_MISSING: return "Model files are missing. Import the pinned model to use it offline.";
    case PLANB_LLM_INTEGRITY_ERROR: return "A model or runtime file failed verification.";
    case PLANB_LLM_PROVIDER_UNAVAILABLE: return "No compatible inference provider could be opened for the requested device and model.";
    case PLANB_LLM_INFERENCE_ERROR: return "Inference failed.";
    case PLANB_LLM_RESOURCE_ERROR: return "An inference resource could not be opened or allocated.";
    }
    return "Unknown inference status.";
}

planb_llm_status planb_llm_cancel_create(planb_llm_cancel** result) {
    if (!result)
        return PLANB_LLM_INVALID_ARGUMENT;
    *result = nullptr;
    return inference_status([&] { *result = new planb_llm_cancel; });
}

void planb_llm_cancel_request(planb_llm_cancel* cancel) {
    if (cancel)
        cancel->source.request_stop();
}

void planb_llm_cancel_destroy(planb_llm_cancel* cancel) {
    delete cancel;
}

planb_llm_status planb_llm_embedder_open(planb_llm_embedding_variant variant, const char* runtime_path,
                                        const char* model_directory, const planb_llm_cancel* cancel,
                                        planb_llm_embedder** result) {
    return planb_llm_embedder_open_with_options(variant, runtime_path, model_directory, nullptr, cancel, result);
}

planb_llm_status planb_llm_embedder_open_with_options(planb_llm_embedding_variant variant, const char* runtime_path,
    const char* model_directory, const planb_llm_session_options* options, const planb_llm_cancel* cancel,
    planb_llm_embedder** result) {
    if (!result)
        return PLANB_LLM_INVALID_ARGUMENT;
    *result = nullptr;
    if (!planb::llm::detail::valid_session_options(options))
        return PLANB_LLM_INVALID_ARGUMENT;
    const bool direct = planb::llm::detail::direct_openvino(options);
    if ((variant != PLANB_LLM_E5_INT8 && variant != PLANB_LLM_E5_FP32 && variant != PLANB_LLM_E5_FP16) ||
        !runtime_path || !*runtime_path || (model_directory && !*model_directory) ||
        (direct != (variant == PLANB_LLM_E5_FP16)) || (direct && !model_directory))
        return PLANB_LLM_INVALID_ARGUMENT;
    const auto stop = stop_token(cancel);
    if (stop.stop_requested())
        return PLANB_LLM_CANCELLED;
#ifndef PLANB_LLM_OPENVINO
    if (direct)
        return PLANB_LLM_PROVIDER_UNAVAILABLE;
#endif
#ifdef PLANB_LLM_ONNX_CPU
    return inference_status([&] {
        using namespace planb::llm;
        const auto runtime = detail::utf8_path(runtime_path);
        if (!runtime.is_absolute())
            throw InferenceError(PLANB_LLM_INVALID_ARGUMENT);
        const auto model = model_directory ? detail::utf8_path(model_directory) : std::filesystem::path{};
        const auto& manifest = embedding_manifest(variant);
        const auto resolved = resolve_model(manifest, model_storage(), model, stop);
        auto handle = std::make_unique<planb_llm_embedder>(runtime, manifest, resolved, options, stop);
        detail::check_stop(stop);
        *result = handle.release();
    });
#else
    return PLANB_LLM_PROVIDER_UNAVAILABLE;
#endif
}

void planb_llm_embedder_destroy(planb_llm_embedder* embedder) {
    delete embedder;
}

planb_llm_status planb_llm_embedder_info(const planb_llm_embedder* embedder, planb_llm_provider_info* result) {
    if (!embedder || !result)
        return PLANB_LLM_INVALID_ARGUMENT;
#ifdef PLANB_LLM_ONNX_CPU
#ifdef PLANB_LLM_OPENVINO
    if (embedder->openvino) {
        *result = {embedder->openvino->provider(), planb::llm::detail::openvino_version, embedder->revision.c_str(),
            embedder->signature.c_str(), planb::llm::detail::openvino_tokens, PLANB_LLM_EMBEDDING_DIMENSIONS};
        return PLANB_LLM_OK;
    }
#endif
    *result = {embedder->ort->provider(), planb::llm::detail::ort_runtime_version, embedder->revision.c_str(),
        embedder->signature.c_str(), planb::llm::detail::e5_max_tokens, PLANB_LLM_EMBEDDING_DIMENSIONS};
    return PLANB_LLM_OK;
#else
    return PLANB_LLM_PROVIDER_UNAVAILABLE;
#endif
}

planb_llm_status planb_llm_embedder_selection(const planb_llm_embedder* embedder, planb_llm_selection* result) {
    if (!embedder || !result)
        return PLANB_LLM_INVALID_ARGUMENT;
#ifdef PLANB_LLM_ONNX_CPU
#ifdef PLANB_LLM_OPENVINO
    if (embedder->openvino) {
        *result = embedder->openvino->selection();
        return PLANB_LLM_OK;
    }
#endif
    *result = embedder->ort->selection();
    return PLANB_LLM_OK;
#else
    return PLANB_LLM_PROVIDER_UNAVAILABLE;
#endif
}

planb_llm_status planb_llm_embed(const planb_llm_embedder* embedder, const planb_llm_text* texts,
                               size_t count, const planb_llm_cancel* cancel, float* output,
                               size_t output_floats) {
    if (!embedder || !texts || count == 0 || count > PLANB_LLM_MAX_BATCH || !output ||
        output_floats < count * PLANB_LLM_EMBEDDING_DIMENSIONS)
        return PLANB_LLM_INVALID_ARGUMENT;
    const std::span input(texts, count);
    for (const auto& text : input) {
        if (!planb::llm::detail::valid_utf8_buffer({text.utf8, text.bytes}) ||
            (text.role != PLANB_LLM_QUERY && text.role != PLANB_LLM_PASSAGE))
            return PLANB_LLM_INVALID_ARGUMENT;
    }
    const auto stop = stop_token(cancel);
    if (stop.stop_requested())
        return PLANB_LLM_CANCELLED;
#ifdef PLANB_LLM_ONNX_CPU
    return inference_status([&] {
        std::vector<float> vectors(count * PLANB_LLM_EMBEDDING_DIMENSIONS);
        using namespace planb::llm::detail;
#ifdef PLANB_LLM_OPENVINO
        if (embedder->openvino) {
            for (size_t i = 0; i < count; ++i) {
                const auto tokens = embedder->tokenizer.batch(input.subspan(i, 1), stop, openvino_tokens);
                const auto hidden = embedder->openvino->run(tokens, 0, stop);
                pool_e5(tokens, hidden, std::span(vectors).subspan(i * PLANB_LLM_EMBEDDING_DIMENSIONS,
                                                                 PLANB_LLM_EMBEDDING_DIMENSIONS), stop);
            }
        } else
#endif
        {
            auto tokens = embedder->tokenizer.batch(input, stop);
            const auto prediction = embedder->ort->run(tokens, "last_hidden_state", stop);
            const std::array<int64_t, 3> shape{tokens.shape[0], tokens.shape[1], PLANB_LLM_EMBEDDING_DIMENSIONS};
            pool_e5(tokens, embedder->ort->output(*prediction, shape), vectors, stop);
        }
        planb::llm::detail::check_stop(stop);
        std::ranges::copy(vectors, output);
    });
#else
    return PLANB_LLM_PROVIDER_UNAVAILABLE;
#endif
}
