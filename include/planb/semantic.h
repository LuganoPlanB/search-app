// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef PLANB_SEMANTIC_H
#define PLANB_SEMANTIC_H

#include <planb/search.h>
#include <planb/llm.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PLANB_SEARCH_DOMAIN_LLM UINT32_C(4)
#define PLANB_SEARCH_SEMANTIC_QUOTA INT32_C(1)
#define PLANB_SEARCH_SEMANTIC_REBUILD_REQUIRED INT32_C(2)
#define PLANB_SEARCH_SEMANTIC_UNQUALIFIED_MODEL INT32_C(3)
#define PLANB_SEARCH_SEMANTIC_RESULT_MAX UINT32_C(256)
#define PLANB_SEARCH_SEMANTIC_TEXT_MAX UINT32_C(1048576)

typedef struct planb_search_semantic planb_search_semantic;
typedef struct planb_search_semantic_results planb_search_semantic_results;

typedef struct planb_search_semantic_source {
    planb_search_utf8_view path; /* Absolute native path, UTF-8. */
    planb_search_utf8_view member; /* Recoll ipath, empty for an outer file. */
    planb_search_utf8_view revision; /* Changes whenever source text or identity changes. */
} planb_search_semantic_source;

/* Mandatory policy for the selected profile and current source revision. Return
 * positive to allow index storage and retrieval. The SDK also checks OS read
 * access to the outer file. May run on concurrent refresh and query threads. */
typedef int (*planb_search_semantic_access_fn)(void *context,
    const planb_search_semantic_source *source);

typedef struct planb_search_semantic_model {
    uint32_t size;
    planb_llm_embedding_variant variant;
    const char *runtime_path;
    const char *model_directory;
    /* INT8 and FP32 require NULL or CPU options. FP16 requires explicit
     * OpenVINO NPU or GPU options and a dedicated directory for that device.
     * Older callers default to CPU. */
    const planb_llm_session_options *session;
} planb_search_semantic_model;

typedef struct planb_search_semantic_options {
    uint32_t size;
    uint32_t reserved;
    const char *directory; /* Dedicated profile directory under a trusted private parent. */
    uint64_t disk_quota_bytes; /* Combined active + staged payload budget. */
    planb_search_semantic_access_fn access;
    void *access_context;
    const planb_search_semantic_model *model;
} planb_search_semantic_options;

typedef struct planb_search_semantic_document {
    planb_search_semantic_source source;
    planb_search_utf8_view text; /* Exact UTF-8 extraction, excluding transport framing. */
} planb_search_semantic_document;

/* A refresh supplies a complete snapshot of the allowed Recoll document
 * versions. For unchanged versions text can be omitted. For a new version or
 * model, fetch text through this callback when text.data is NULL. Callback
 * views need only survive until the next callback or the refresh returns. */
typedef planb_search_status (*planb_search_semantic_extract_fn)(void *context,
    const planb_search_semantic_source *source, planb_search_utf8_view *text);

typedef struct planb_search_semantic_refresh_info {
    uint32_t size;
    uint32_t reserved;
    uint64_t reused_documents;
    uint64_t embedded_passages;
    uint64_t documents;
    uint64_t passages;
    uint64_t active_bytes;
} planb_search_semantic_refresh_info;

typedef struct planb_search_semantic_hit {
    uint32_t size;
    float similarity;
    planb_search_semantic_source source;
    uint64_t start_byte;
    planb_search_utf8_view passage;
} planb_search_semantic_hit;

/* Opening this separate handle opts in to offline AI. Wait for in-flight
 * calls before release. Purge removes this handle's snapshot without touching
 * filenames, Recoll files or model files. */
PLANB_SEARCH_API planb_search_status planb_search_semantic_open(
    const planb_search_semantic_options *options, const planb_llm_cancel *cancel,
    planb_search_semantic **out);
PLANB_SEARCH_API void planb_search_semantic_release(planb_search_semantic *index);
PLANB_SEARCH_API planb_search_status planb_search_semantic_selection(
    const planb_search_semantic *index, planb_llm_selection *out);
PLANB_SEARCH_API planb_search_status planb_search_semantic_purge(planb_search_semantic *index);
/* Remove the on-disk snapshot and staging file from a closed private profile.
 * The existing profile lock marker is required. No model or runtime is opened.
 * Missing directories are successful. An open profile returns BUSY. */
PLANB_SEARCH_API planb_search_status planb_search_semantic_purge_directory(const char *directory);

/* Run refresh on a background worker. It may overlap queries, which continue
 * on the committed generation. A different model rebuilds every passage and
 * replaces the generation atomically on success. A NULL model uses the active
 * model. Omitted sources are deleted in the same transaction. */
PLANB_SEARCH_API planb_search_status planb_search_semantic_refresh(
    planb_search_semantic *index, const planb_search_semantic_document *documents, size_t count,
    const planb_search_semantic_model *model, planb_search_semantic_extract_fn extract,
    void *extract_context, const planb_llm_cancel *cancel, planb_search_semantic_refresh_info *info);
PLANB_SEARCH_API planb_search_status planb_search_semantic_query(
    const planb_search_semantic *index, planb_search_utf8_view query, uint32_t limit,
    const planb_llm_cancel *cancel, planb_search_semantic_results **out);
PLANB_SEARCH_API size_t planb_search_semantic_results_count(const planb_search_semantic_results *results);
/* Set out->size. Views are borrowed from the result. Physical and profile
 * access are checked again before returning each hit. */
PLANB_SEARCH_API planb_search_status planb_search_semantic_results_hit(
    const planb_search_semantic_results *results, size_t index, planb_search_semantic_hit *out);
PLANB_SEARCH_API void planb_search_semantic_results_release(planb_search_semantic_results *results);

#define PLANB_SEARCH_HYBRID_SEMANTIC UINT32_C(4)
#define PLANB_SEARCH_HYBRID_RERANK UINT32_C(8)
#define PLANB_SEARCH_HYBRID_JOINT_PAIRS UINT32_C(12)
#define PLANB_SEARCH_HYBRID_JOINT_SOURCE_LIMIT UINT32_C(24)

typedef struct planb_search_hybrid_ai_options {
    uint32_t size;
    uint32_t rerank_limit; /* 0..PLANB_LLM_MAX_BATCH. A nonzero value enables reranking when supplied. */
    const planb_search_semantic *semantic;
    const planb_llm_reranker *reranker;
    const planb_llm_cancel *cancel; /* Optional AI-only stop request. */
    planb_search_utf8_view text;
} planb_search_hybrid_ai_options;

typedef struct planb_search_hybrid_ai_event_info {
    uint32_t size;
    uint32_t reserved;
    planb_search_hybrid_health semantic_health;
    planb_search_hybrid_health rerank_health;
    planb_search_semantic_hit semantic; /* Borrowed, size zero when absent. */
} planb_search_hybrid_ai_event_info;

/* Preserve the deterministic filename and Recoll providers. This SDK build
 * keeps the AI lanes disabled under the held-out qualification result.
 * The explicit extension, kind and path restrictions still apply when AI
 * options are supplied. NULL AI options select the existing mode. */
PLANB_SEARCH_API planb_search_status planb_search_hybrid_open_ai(const planb_search_hybrid_options *options,
    const planb_search_hybrid_ai_options *ai, planb_search_hybrid_query **out);
/* Opt in to a joint configuration. Semantic passages are scored privately
 * before admission under the configuration rules below.
 * The per-source limit must be 24, rerank_limit must be 12, and the active
 * semantic generation must use the pinned E5 INT8 or explicitly opened
 * experimental E5 FP16 profile. Missing models,
 * different valid limits, failed scoring and AI-only cancellation preserve
 * deterministic filename and Recoll providers. Keep passed handles alive
 * until query release. */
PLANB_SEARCH_API planb_search_status planb_search_hybrid_open_joint(const planb_search_hybrid_options *options,
    const planb_search_hybrid_ai_options *ai, planb_search_hybrid_query **out);
PLANB_SEARCH_API planb_search_status planb_search_hybrid_event_get_ai(
    const planb_search_hybrid_event *event, planb_search_hybrid_ai_event_info *out);

#ifdef __cplusplus
}
#endif
#endif
