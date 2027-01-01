// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef PLANB_LLM_H
#define PLANB_LLM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PLANB_LLM_API_VERSION 1
#define PLANB_LLM_EMBEDDING_DIMENSIONS 384
#define PLANB_LLM_MAX_BATCH 16
#define PLANB_LLM_MAX_TEXT_BYTES 65536

typedef struct planb_llm_embedder planb_llm_embedder;
typedef struct planb_llm_reranker planb_llm_reranker;
typedef struct planb_llm_cancel planb_llm_cancel;

typedef int32_t planb_llm_status;
enum {
    PLANB_LLM_OK = 0,
    PLANB_LLM_INVALID_ARGUMENT,
    PLANB_LLM_CANCELLED,
    PLANB_LLM_MODEL_MISSING,
    PLANB_LLM_INTEGRITY_ERROR,
    PLANB_LLM_PROVIDER_UNAVAILABLE,
    PLANB_LLM_INFERENCE_ERROR,
    PLANB_LLM_RESOURCE_ERROR
};

typedef int32_t planb_llm_embedding_variant;
enum {
    PLANB_LLM_E5_INT8 = 0,
    PLANB_LLM_E5_FP32 = 1,
    PLANB_LLM_E5_FP16 = 2
};

typedef int32_t planb_llm_text_role;
enum {
    PLANB_LLM_QUERY = 0,
    PLANB_LLM_PASSAGE = 1
};

typedef struct planb_llm_text {
    const char* utf8;
    size_t bytes;
    planb_llm_text_role role;
} planb_llm_text;

typedef struct planb_llm_utf8 {
    const char* data;
    size_t bytes;
} planb_llm_utf8;

typedef struct planb_llm_provider_info {
    const char* provider;
    const char* runtime_version;
    const char* model_revision;
    const char* signature;
    size_t max_tokens;
    size_t dimensions;
} planb_llm_provider_info;

typedef int32_t planb_llm_mode;
enum {
    PLANB_LLM_CPU = 0,
    PLANB_LLM_ONNX_HARDWARE = 1,
    PLANB_LLM_ONNX_FORCE_NPU,
    PLANB_LLM_ONNX_FORCE_GPU,
    PLANB_LLM_OPENVINO_NPU,
    PLANB_LLM_OPENVINO_GPU
};

typedef int32_t planb_llm_device;
enum { PLANB_LLM_DEVICE_CPU = 0, PLANB_LLM_DEVICE_NPU, PLANB_LLM_DEVICE_GPU };

typedef int32_t planb_llm_placement;
enum {
    PLANB_LLM_PLACEMENT_UNKNOWN = 0,
    PLANB_LLM_PLACEMENT_CPU,
    PLANB_LLM_PLACEMENT_HARDWARE,
    PLANB_LLM_PLACEMENT_MIXED
};

typedef int32_t planb_llm_selection_reason;
enum {
    PLANB_LLM_SELECTED = 0,
    PLANB_LLM_CPU_REQUESTED,
    PLANB_LLM_UNSUPPORTED_PLATFORM,
    PLANB_LLM_NO_INSTALLED_PROVIDER,
    PLANB_LLM_PROVIDER_REGISTRATION_FAILED,
    PLANB_LLM_GRAPH_REJECTED,
    PLANB_LLM_PLACEMENT_REJECTED,
    PLANB_LLM_SETUP_TIMED_OUT,
    PLANB_LLM_SETUP_BUSY,
    PLANB_LLM_SETUP_FAILED
};

enum {
    PLANB_LLM_PHASE_DISCOVERY = 1u << 0,
    PLANB_LLM_PHASE_REGISTRATION = 1u << 1,
    PLANB_LLM_PHASE_GRAPH_SETUP = 1u << 2,
    PLANB_LLM_PHASE_READY = 1u << 3
};

/* An EP is native code supplied by the host. Use a qualified local
   installation with trusted dependencies and an absolute UTF-8 DLL path.
   The SDK checks the exact byte count and lowercase SHA-256 before loading. */
typedef struct planb_llm_installed_provider {
    const char* library_path;
    uint64_t bytes;
    const char* sha256;
} planb_llm_installed_provider;

/* Initialize size to sizeof(planb_llm_session_options). Forced ONNX modes are
   for diagnostics and require a matching device without any CPU fallback.
   CPU ignores the installed provider list. Hardware accepts up to eight entries and a setup
   timeout up to 60000 ms (zero uses the SDK default). Experimental direct
   OpenVINO modes require the pinned openvino_c.dll and E5 FP16 or the float
   mMARCO reranker. They take no EP entries or ORT setup timeout and never
   fall back. The SDK checks cancellation around synchronous device setup
   and between inference requests. */
typedef struct planb_llm_session_options {
    size_t size;
    planb_llm_mode mode;
    const planb_llm_installed_provider* installed_providers;
    size_t installed_provider_count;
    uint32_t setup_timeout_ms;
} planb_llm_session_options;

/* Selection describes the admitted graph. last_hardware_placement records
   the last observed hardware attempt, including a rejected mixed placement.
   run_succeeded is set after a successful inference on the selected session.
   Device identifiers are ORT's reported vendor and device IDs. Direct
   OpenVINO reports zero for unavailable IDs and unknown operator placement.
   Its device is confirmed by the compiled model's execution-device property. */
typedef struct planb_llm_selection {
    planb_llm_mode requested;
    planb_llm_device device;
    uint32_t vendor_id;
    uint32_t device_id;
    planb_llm_placement placement;
    planb_llm_placement last_hardware_placement;
    planb_llm_selection_reason reason;
    uint32_t phases;
    int32_t run_succeeded;
} planb_llm_selection;

/* Result strings have static lifetime. */
const char* planb_llm_status_string(planb_llm_status status);

/* Cancellation is one-shot. Request may run concurrently with an operation.
   Keep the handle alive until all requests and operations have returned. */
planb_llm_status planb_llm_cancel_create(planb_llm_cancel** result);
void planb_llm_cancel_request(planb_llm_cancel* cancel);
void planb_llm_cancel_destroy(planb_llm_cancel* cancel);

/* The runtime must be an absolute UTF-8 path to a pinned ONNX Runtime CPU
   library in a trusted directory. A null model directory uses the verified
   local registry and Hugging Face cache. No operation uses the network.
   An unsuccessful open sets *result to null. */
planb_llm_status planb_llm_embedder_open(planb_llm_embedding_variant variant,
                                        const char* runtime_path, const char* model_directory,
                                        const planb_llm_cancel* cancel, planb_llm_embedder** result);
/* Null options use CPU. Options and their strings are borrowed for the call. */
planb_llm_status planb_llm_embedder_open_with_options(planb_llm_embedding_variant variant,
    const char* runtime_path, const char* model_directory, const planb_llm_session_options* options,
    const planb_llm_cancel* cancel, planb_llm_embedder** result);
planb_llm_status planb_llm_embedder_selection(const planb_llm_embedder* embedder, planb_llm_selection* result);
void planb_llm_embedder_destroy(planb_llm_embedder* embedder);

/* Readable until embedder destruction. Calls on one handle may run concurrently.
   Wait for calls to return before destroying the handle. */
planb_llm_status planb_llm_embedder_info(const planb_llm_embedder* embedder,
                                       planb_llm_provider_info* result);

/* Row-major float32 output, one L2-normalized vector per input. The output
   buffer is unchanged on failure or cancellation. Null text is valid only
   for zero bytes. Accepts 1 through PLANB_LLM_MAX_BATCH inputs. */
planb_llm_status planb_llm_embed(const planb_llm_embedder* embedder, const planb_llm_text* texts,
                               size_t count, const planb_llm_cancel* cancel, float* output,
                               size_t output_floats);

/* Open the pinned mMARCO mMiniLMv2 CPU reranker with the same offline and
   lifetime rules as an embedder. Provider info reports one output per pair. */
planb_llm_status planb_llm_reranker_open(const char* runtime_path, const char* model_directory,
                                       const planb_llm_cancel* cancel, planb_llm_reranker** result);
planb_llm_status planb_llm_reranker_open_with_options(const char* runtime_path, const char* model_directory,
    const planb_llm_session_options* options, const planb_llm_cancel* cancel, planb_llm_reranker** result);
planb_llm_status planb_llm_reranker_selection(const planb_llm_reranker* reranker, planb_llm_selection* result);
void planb_llm_reranker_destroy(planb_llm_reranker* reranker);
planb_llm_status planb_llm_reranker_info(const planb_llm_reranker* reranker,
                                      planb_llm_provider_info* result);

/* Score 1 through PLANB_LLM_MAX_BATCH passages in input order. Higher raw
   logits rank first. The model's scores have no probability interpretation.
   Preserve input order for equal scores. Output stays unchanged on failure
   or cancellation. Calls may run concurrently on one live handle. */
planb_llm_status planb_llm_rerank(const planb_llm_reranker* reranker, planb_llm_utf8 query,
                                 const planb_llm_utf8* passages, size_t count,
                                 const planb_llm_cancel* cancel, float* logits, size_t logits_count);

#ifdef __cplusplus
}
#endif
#endif
