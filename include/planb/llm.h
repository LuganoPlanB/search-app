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
    PLANB_LLM_E5_FP32 = 1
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
