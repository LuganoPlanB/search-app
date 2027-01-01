// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef PLANB_MEDIA_H
#define PLANB_MEDIA_H

#include <planb/search.h>
#include <planb/llm.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PLANB_SEARCH_DOMAIN_MEDIA UINT32_C(5)
#define PLANB_SEARCH_MEDIA_CLI_MISSING INT32_C(1)
#define PLANB_SEARCH_MEDIA_CLI_IDENTITY INT32_C(2)
#define PLANB_SEARCH_MEDIA_CLI_INCOMPATIBLE INT32_C(3)
#define PLANB_SEARCH_MEDIA_MODEL_MISSING INT32_C(4)
#define PLANB_SEARCH_MEDIA_MODEL_INVALID INT32_C(5)
#define PLANB_SEARCH_MEDIA_PROCESS_FAILED INT32_C(6)
#define PLANB_SEARCH_MEDIA_OUTPUT_LIMIT INT32_C(7)
#define PLANB_SEARCH_MEDIA_TRANSCRIPT_INVALID INT32_C(8)
#define PLANB_SEARCH_MEDIA_SOURCE_CHANGED INT32_C(9)
#define PLANB_SEARCH_MEDIA_INDEX_LIMIT INT32_C(10)
#define PLANB_SEARCH_MEDIA_OFFLINE_GGML_SRT UINT64_C(1)
#define PLANB_SEARCH_MEDIA_VERSION_CAPACITY 64

typedef struct planb_search_media_cli {
    uint32_t size;
    uint32_t reserved;
    const char *path; /* Absolute UTF-8 executable path in a trusted installation. */
    const char *release_version; /* From the approved artifact manifest. */
    const char *sha256; /* Lowercase SHA-256 from the same manifest. */
    uint64_t bytes;
} planb_search_media_cli;

typedef struct planb_search_media_capability {
    uint32_t size;
    uint32_t reserved;
    uint64_t flags;
    char release_version[PLANB_SEARCH_MEDIA_VERSION_CAPACITY];
} planb_search_media_capability;

/* An explicit opt-in probe. Supply the executable identity from a trusted
 * release manifest and set out->size. The SDK verifies the executable before
 * invoking --help. No media or model is opened and no inference is started.
 * The returned version identifies the verified artifact. */
PLANB_SEARCH_API planb_search_status planb_search_media_probe(
    const planb_search_media_cli *cli, planb_search_media_capability *out);

typedef struct planb_search_media_index planb_search_media_index;
typedef struct planb_search_media_results planb_search_media_results;

typedef struct planb_search_media_source {
    planb_search_utf8_view path; /* Absolute media path. */
    planb_search_utf8_view revision; /* Host's discovery version. */
} planb_search_media_source;

/* Return positive only when this version is currently eligible for indexing
 * and retrieval. The SDK also checks OS read access. Callbacks can run on
 * concurrent threads. They must not throw. */
typedef int (*planb_search_media_access_fn)(void *context, const planb_search_media_source *source);

typedef struct planb_search_media_index_options {
    uint32_t size;
    uint32_t reserved;
    const char *directory; /* Dedicated media profile under a trusted local parent. */
    const planb_search_utf8_view *watched_roots; /* Complete set of local source roots. */
    size_t watched_root_count;
    planb_search_media_access_fn access;
    void *access_context;
} planb_search_media_index_options;

#define PLANB_SEARCH_MEDIA_WHISPER_TURBO UINT32_C(1)
#define PLANB_SEARCH_MEDIA_WHISPER_TINY UINT32_C(2)
#define PLANB_SEARCH_MEDIA_MAX_RESULTS UINT32_C(256)

typedef struct planb_search_media_request {
    uint32_t size;
    uint32_t model; /* Select one of the pinned multilingual weights. */
    uint32_t timeout_ms; /* 1..86400000, helper execution only. */
    uint32_t reserved;
    planb_search_media_source source;
    const char *model_path; /* Optional explicit absolute GGML file; otherwise use shared cache. */
} planb_search_media_request;

typedef struct planb_search_media_hit {
    uint32_t size;
    uint32_t reserved;
    planb_search_media_source source;
    uint64_t start_ms;
    uint64_t end_ms;
    planb_search_utf8_view text;
} planb_search_media_hit;

/* Opening a profile only loads its private SDK index. It does not launch a
 * helper or resolve model files. Keep access_context valid until releasing the
 * index and its results. Do not release handles during their in-flight calls. */
PLANB_SEARCH_API planb_search_status planb_search_media_index_open(
    const planb_search_media_index_options *options, planb_search_media_index **out);
PLANB_SEARCH_API void planb_search_media_index_release(planb_search_media_index *index);

/* Run one explicit offline CPU job and publish the complete validated SRT.
 * The approved binary must implement the capability reported by the probe.
 * Use a worker thread. Failure, cancellation or a stale source does not publish
 * partial cues. Concurrent attempts for the same source return BUSY. */
PLANB_SEARCH_API planb_search_status planb_search_media_transcribe(
    planb_search_media_index *index, const planb_search_media_cli *cli,
    const planb_search_media_request *request, const planb_llm_cancel *cancel);

/* Remove the indexed cues for this absolute path, and invalidate any
 * in-flight job for it. Works after discovery reports the file deleted. */
PLANB_SEARCH_API planb_search_status planb_search_media_index_remove(
    planb_search_media_index *index, planb_search_utf8_view path);

/* Literal UTF-8 substring, ASCII case-insensitive, in path/timestamp order.
 * Limit is 1..PLANB_SEARCH_MEDIA_MAX_RESULTS. Views returned by results_hit
 * live until releasing the results. Each hit rechecks version and access. */
PLANB_SEARCH_API planb_search_status planb_search_media_query(
    const planb_search_media_index *index, planb_search_utf8_view query,
    uint32_t limit, planb_search_media_results **out);
PLANB_SEARCH_API size_t planb_search_media_results_count(const planb_search_media_results *results);
PLANB_SEARCH_API planb_search_status planb_search_media_results_hit(
    const planb_search_media_results *results, size_t position, planb_search_media_hit *out);
PLANB_SEARCH_API void planb_search_media_results_release(planb_search_media_results *results);

#ifdef __cplusplus
}
#endif

#endif
