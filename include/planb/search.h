// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef PLANB_SEARCH_H
#define PLANB_SEARCH_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#if defined(PLANB_SEARCH_BUILDING_DLL)
#define PLANB_SEARCH_API __declspec(dllexport)
#else
#define PLANB_SEARCH_API __declspec(dllimport)
#endif
#else
#define PLANB_SEARCH_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define PLANB_SEARCH_ABI_VERSION UINT32_C(1)

typedef int32_t planb_search_code;
#define PLANB_SEARCH_OK ((planb_search_code)0)
#define PLANB_SEARCH_INVALID_ARGUMENT ((planb_search_code)1)
#define PLANB_SEARCH_ABI_MISMATCH ((planb_search_code)2)
#define PLANB_SEARCH_UNSUPPORTED ((planb_search_code)3)
#define PLANB_SEARCH_OUT_OF_MEMORY ((planb_search_code)4)
#define PLANB_SEARCH_IO_ERROR ((planb_search_code)5)
#define PLANB_SEARCH_ACCESS_DENIED ((planb_search_code)6)
#define PLANB_SEARCH_CANCELLED ((planb_search_code)7)
#define PLANB_SEARCH_PARTIAL ((planb_search_code)8)
#define PLANB_SEARCH_SHUTDOWN ((planb_search_code)9)
#define PLANB_SEARCH_INTERNAL_ERROR ((planb_search_code)10)
#define PLANB_SEARCH_BUFFER_TOO_SMALL ((planb_search_code)11)
#define PLANB_SEARCH_TIMED_OUT ((planb_search_code)12)
#define PLANB_SEARCH_BUSY ((planb_search_code)13)

#define PLANB_SEARCH_DOMAIN_SDK UINT32_C(0)
#define PLANB_SEARCH_DOMAIN_FFSSW UINT32_C(1)
#define PLANB_SEARCH_DOMAIN_RECOLL UINT32_C(2)
#define PLANB_SEARCH_DOMAIN_WIN32 UINT32_C(3)
typedef struct planb_search_status {
    planb_search_code code; /* Stable SDK result code. */
    uint32_t domain;       /* Domain of detail. */
    int32_t detail;        /* Provider code for diagnostics, zero for the SDK. */
    uint32_t reserved;
} planb_search_status;

#define PLANB_SEARCH_CAP_FOLDER UINT64_C(1)
#define PLANB_SEARCH_CAP_REGEX UINT64_C(2)
#define PLANB_SEARCH_CAP_HYBRID UINT64_C(4)
#define PLANB_SEARCH_PATH_WINDOWS_UTF16 UINT32_C(1)
#define PLANB_SEARCH_PATH_LINUX_ESCAPED_UTF16 UINT32_C(2)

typedef struct planb_search_capabilities {
    uint32_t size;
    uint32_t path_encoding;
    uint64_t flags;
} planb_search_capabilities;
#define PLANB_SEARCH_CAPABILITIES_V1_SIZE UINT32_C(16)

typedef struct planb_search_engine planb_search_engine;
typedef struct planb_search_root planb_search_root;
typedef struct planb_search_query planb_search_query;

typedef struct planb_search_engine_options {
    uint32_t size;
    uint32_t abi_version;
    uint64_t required_capabilities;
    uint64_t reserved;
} planb_search_engine_options;
#define PLANB_SEARCH_ENGINE_OPTIONS_V1_SIZE UINT32_C(24)

/* A synchronous cancellation poll. Return nonzero to cancel. Do not throw. */
typedef int (*planb_search_cancel_fn)(void *context);
#define PLANB_SEARCH_ROOT_FOLDER UINT32_C(1)
typedef struct planb_search_root_options {
    uint32_t size;
    uint32_t kind;
    const uint16_t *path;
    size_t path_units;
    planb_search_cancel_fn cancel;
    void *context;
} planb_search_root_options;
#define PLANB_SEARCH_ROOT_OPTIONS_V1_SIZE UINT32_C(40)

#define PLANB_SEARCH_QUERY_IGNORE_CASE UINT32_C(1)
#define PLANB_SEARCH_QUERY_FILES_ONLY UINT32_C(2)
#define PLANB_SEARCH_QUERY_DIRECTORIES_ONLY UINT32_C(4)
#define PLANB_SEARCH_QUERY_FULL_PATH UINT32_C(8)
#define PLANB_SEARCH_QUERY_WILDCARD UINT32_C(16)
#define PLANB_SEARCH_QUERY_REGEX UINT32_C(32)
typedef struct planb_search_query_options {
    uint32_t size;
    uint32_t flags;
    const uint16_t *text;
    size_t text_units;
    const uint16_t *extension;
    size_t extension_units;
} planb_search_query_options;
#define PLANB_SEARCH_QUERY_OPTIONS_V1_SIZE UINT32_C(40)

typedef struct planb_search_query_info {
    uint32_t size;
    uint32_t reserved;
    uint64_t root_id;    /* Process-local ID for this root opening. */
    uint64_t generation; /* Provider generation, scoped to root_id. */
    uint64_t skipped;    /* Coverage omissions reported at folder acquisition. */
} planb_search_query_info;
#define PLANB_SEARCH_QUERY_INFO_V1_SIZE UINT32_C(32)

typedef uint32_t planb_search_entry_id;
#define PLANB_SEARCH_KIND_UNKNOWN UINT32_C(0)
#define PLANB_SEARCH_KIND_FILE UINT32_C(1)
#define PLANB_SEARCH_KIND_DIRECTORY UINT32_C(2)
typedef struct planb_search_hit {
    planb_search_entry_id id; /* Use with the query that returned it. */
    uint32_t kind;
} planb_search_hit;
#define PLANB_SEARCH_PAGE_MAX UINT32_C(256)

/* Set each size field before calling. Larger structures may append fields. */
PLANB_SEARCH_API uint32_t planb_search_get_abi_version(void);
PLANB_SEARCH_API planb_search_status planb_search_get_capabilities(planb_search_capabilities *out);
PLANB_SEARCH_API planb_search_status planb_search_engine_open(
    const planb_search_engine_options *options, planb_search_engine **out);
/* Closing admission is idempotent and can overlap calls on live handles. */
PLANB_SEARCH_API void planb_search_engine_shutdown(planb_search_engine *engine);
PLANB_SEARCH_API void planb_search_engine_release(planb_search_engine *engine);

/* A PARTIAL folder scan transfers ownership. All other errors set *out to NULL. */
PLANB_SEARCH_API planb_search_status planb_search_root_open(planb_search_engine *engine,
    const planb_search_root_options *options, planb_search_root **out);
PLANB_SEARCH_API void planb_search_root_release(planb_search_root *root);

PLANB_SEARCH_API planb_search_status planb_search_query_open(const planb_search_root *root,
    const planb_search_query_options *options, planb_search_query **out);
PLANB_SEARCH_API planb_search_status planb_search_query_get_info(const planb_search_query *query,
    planb_search_query_info *out);
/* One reader per query. Capacity is 1..PLANB_SEARCH_PAGE_MAX. Success with *written=0 is EOF.
 * The optional poll runs on the reader's thread before exposing a nonempty page.
 * Cancellation is permanent. An error leaves *written zero and hits untouched. */
PLANB_SEARCH_API planb_search_status planb_search_query_next(planb_search_query *query,
    planb_search_hit *hits, size_t capacity, size_t *written,
    planb_search_cancel_fn cancel, void *context);
/* May overlap a read. Wait for all calls on a query to finish before release. */
PLANB_SEARCH_API void planb_search_query_cancel(planb_search_query *query);
/* Capacity and required count include the terminator. To measure, use NULL and zero.
 * BUFFER_TOO_SMALL supplies the required units and leaves the buffer untouched. */
PLANB_SEARCH_API planb_search_status planb_search_hit_name(const planb_search_query *query,
    planb_search_entry_id id, uint16_t *buffer, size_t capacity, size_t *required);
PLANB_SEARCH_API planb_search_status planb_search_hit_path(const planb_search_query *query,
    planb_search_entry_id id, uint16_t *buffer, size_t capacity, size_t *required);
PLANB_SEARCH_API void planb_search_query_release(planb_search_query *query);

/* Optional content backend. Filename engines never open a Recoll profile. */
typedef struct planb_search_content planb_search_content;
typedef struct planb_search_content_report planb_search_content_report;

#define PLANB_SEARCH_RECOLL_PACKAGE_MISSING INT32_C(1)
#define PLANB_SEARCH_RECOLL_PACKAGE_INVALID INT32_C(2)
#define PLANB_SEARCH_RECOLL_ARCHITECTURE_MISMATCH INT32_C(3)
#define PLANB_SEARCH_RECOLL_PROFILE_INVALID INT32_C(4)
#define PLANB_SEARCH_RECOLL_PROCESS_FAILED INT32_C(5)
#define PLANB_SEARCH_RECOLL_OUTPUT_LIMIT INT32_C(6)
#define PLANB_SEARCH_RECOLL_PROTOCOL_ERROR INT32_C(7)

typedef struct planb_search_content_options {
    uint32_t size;
    uint32_t reserved;
    const uint16_t *bundle_path;
    size_t bundle_path_units;
    const uint16_t *profile_path;
    size_t profile_path_units;
} planb_search_content_options;
#define PLANB_SEARCH_CONTENT_OPTIONS_V1_SIZE UINT32_C(40)

typedef struct planb_search_content_run {
    uint32_t size;
    uint32_t timeout_ms; /* 1..300000 milliseconds, covering the whole child run. */
    planb_search_cancel_fn cancel;
    void *context;
} planb_search_content_run;
#define PLANB_SEARCH_CONTENT_RUN_V1_SIZE UINT32_C(24)

/* Paths are absolute, native Windows UTF-16. The SDK owns the profile directory.
 * One content handle may hold a given profile at a time. Wait for calls before release. */
PLANB_SEARCH_API planb_search_status planb_search_content_open(
    const planb_search_content_options *options, planb_search_content **out);
PLANB_SEARCH_API void planb_search_content_release(planb_search_content *content);

/* Runs the bundled capability probes. A report can accompany a provider error.
 * Its UTF-8 JSON bytes are borrowed until the caller releases the report. */
PLANB_SEARCH_API planb_search_status planb_search_content_probe(
    planb_search_content *content, const planb_search_content_run *run,
    planb_search_content_report **out);
PLANB_SEARCH_API const char *planb_search_content_report_json(
    const planb_search_content_report *report, size_t *bytes);
PLANB_SEARCH_API void planb_search_content_report_release(planb_search_content_report *report);

typedef struct planb_search_content_file {
    const uint16_t *path;
    size_t path_units;
} planb_search_content_file;

#define PLANB_SEARCH_CONTENT_BATCH_MAX UINT32_C(256)
/* Index the given files in place. The command line must fit in 32,767 UTF-16
 * units. A cancelled or failed index batch may have committed some updates. */
PLANB_SEARCH_API planb_search_status planb_search_content_index(
    planb_search_content *content, const planb_search_content_file *files, size_t count,
    const planb_search_content_run *run);

#define PLANB_SEARCH_CONTENT_SYNC_JOURNAL UINT32_C(1)
#define PLANB_SEARCH_CONTENT_SYNC_MAINTENANCE UINT32_C(2)
#define PLANB_SEARCH_CONTENT_SYNC_BEFORE_PROVIDER UINT32_C(1)
#define PLANB_SEARCH_CONTENT_SYNC_AFTER_PROVIDER UINT32_C(2)
#define PLANB_SEARCH_CONTENT_SYNC_AFTER_BATCH UINT32_C(3)
#define PLANB_SEARCH_CONTENT_SYNC_BEFORE_GENERATION UINT32_C(4)
#define PLANB_SEARCH_CONTENT_SYNC_AFTER_GENERATION UINT32_C(5)

/* Notifications run on the calling thread under the profile lock.
 * The callback must return normally and must not reenter the profile. */
typedef void (*planb_search_content_sync_progress_fn)(uint32_t phase, void *context);

typedef struct planb_search_content_sync_options {
    uint32_t size;
    uint32_t flags;
    const uint16_t *root_path;
    size_t root_path_units;
    planb_search_content_sync_progress_fn progress;
    void *context;
} planb_search_content_sync_options;
#define PLANB_SEARCH_CONTENT_SYNC_OPTIONS_V1_SIZE UINT32_C(24)
#define PLANB_SEARCH_CONTENT_SYNC_OPTIONS_V2_SIZE UINT32_C(40)

#define PLANB_SEARCH_CONTENT_COVERAGE_UNKNOWN UINT32_C(0)
#define PLANB_SEARCH_CONTENT_COVERAGE_COMPLETE UINT32_C(1)
#define PLANB_SEARCH_CONTENT_COVERAGE_PARTIAL UINT32_C(2)
#define PLANB_SEARCH_CONTENT_COVERAGE_OFFLINE UINT32_C(3)
#define PLANB_SEARCH_CONTENT_SYNC_RECONCILED UINT64_C(1)
#define PLANB_SEARCH_CONTENT_SYNC_JOURNAL_SOURCE UINT64_C(2)
#define PLANB_SEARCH_CONTENT_SYNC_JOURNAL_GAP UINT64_C(4)
typedef struct planb_search_content_sync_info {
    uint32_t size;
    uint32_t coverage;
    uint64_t processed_generation; /* Last fully processed inventory in this profile. */
    uint64_t index_commits;         /* Successful targeted provider batches. */
    uint64_t inspected;             /* Source occurrences checked in this call. */
    uint64_t submitted;             /* Occurrences handed to the indexer in this call. */
    uint64_t removed;               /* Occurrences explicitly purged in this call. */
    uint64_t failed;                /* Eligible occurrences with unresolved work. */
    uint64_t files_read;            /* Occurrences read directly by the SDK for fingerprinting. */
    uint64_t bytes_read;            /* Bytes read for those fingerprints, excluding Recoll's reads. */
    uint64_t recovery_flags;
} planb_search_content_sync_info;
#define PLANB_SEARCH_CONTENT_SYNC_INFO_V1_SIZE UINT32_C(72)
#define PLANB_SEARCH_CONTENT_SYNC_INFO_V2_SIZE UINT32_C(80)

/* Bind a fresh content profile to one absolute local folder and synchronize
 * the current ffssw inventory. Use the same folder on subsequent calls.
 * The SDK may return PARTIAL with progress. A managed profile accepts only
 * sync writes. Set out->size. See the SDK guide for its source policy. */
PLANB_SEARCH_API planb_search_status planb_search_content_sync(planb_search_content *content,
    const planb_search_content_sync_options *options, const planb_search_content_run *run,
    planb_search_content_sync_info *out);

#define PLANB_SEARCH_CONTENT_LITERAL UINT32_C(0)
#define PLANB_SEARCH_CONTENT_RECOLL_SYNTAX UINT32_C(1)
#define PLANB_SEARCH_CONTENT_LOCATION_UNKNOWN UINT32_C(0)
#define PLANB_SEARCH_CONTENT_LOCATION_PAGE UINT32_C(1)
#define PLANB_SEARCH_CONTENT_LOCATION_LINE UINT32_C(2)
#define PLANB_SEARCH_CONTENT_PAGE_MAX UINT32_C(128)
#define PLANB_SEARCH_CONTENT_TEXT_MAX UINT32_C(4096)

typedef struct planb_search_content_query_options {
    uint32_t size;
    uint32_t mode;
    const char *text;
    size_t text_bytes;
    uint32_t offset;
    uint32_t limit; /* 1..PLANB_SEARCH_CONTENT_PAGE_MAX */
    uint32_t location_kind; /* PAGE or LINE, zero selects PAGE. */
    uint32_t reserved;
} planb_search_content_query_options;
#define PLANB_SEARCH_CONTENT_QUERY_OPTIONS_V1_SIZE UINT32_C(40)

typedef struct planb_search_utf8_view {
    const char *data;
    size_t bytes;
} planb_search_utf8_view;

typedef struct planb_search_content_hit {
    uint32_t size;
    uint32_t location_kind;
    uint32_t location;
    uint32_t reserved;
    planb_search_utf8_view url;
    planb_search_utf8_view ipath;
    planb_search_utf8_view mime_type;
    planb_search_utf8_view title;
    planb_search_utf8_view filename;
    planb_search_utf8_view passage;
} planb_search_content_hit;
#define PLANB_SEARCH_CONTENT_HIT_V1_SIZE UINT32_C(112)

typedef struct planb_search_content_results planb_search_content_results;

/* Results own their strings and can outlive the content handle. An empty page
 * is successful. Send literal user input with mode CONTENT_LITERAL. */
PLANB_SEARCH_API planb_search_status planb_search_content_query(
    planb_search_content *content, const planb_search_content_query_options *options,
    const planb_search_content_run *run, planb_search_content_results **out);
/* Returns the hit count and optionally whether the result has a next page. */
PLANB_SEARCH_API size_t planb_search_content_results_count(
    const planb_search_content_results *results, int *has_more);
/* Set out->size. Views are NUL-terminated UTF-8 and are borrowed from results. */
PLANB_SEARCH_API planb_search_status planb_search_content_results_hit(
    const planb_search_content_results *results, size_t index, planb_search_content_hit *out);
PLANB_SEARCH_API void planb_search_content_results_release(planb_search_content_results *results);

typedef struct planb_search_hybrid_query planb_search_hybrid_query;
typedef struct planb_search_hybrid_event planb_search_hybrid_event;

typedef struct planb_search_hybrid_source {
    const planb_search_root *root;
    planb_search_content *content; /* Optional. Keep open until the query is released. */
} planb_search_hybrid_source;

#define PLANB_SEARCH_HYBRID_ROOTS_MAX UINT32_C(8)
#define PLANB_SEARCH_HYBRID_LIMIT_MAX UINT32_C(256)
#define PLANB_SEARCH_HYBRID_QUEUE_MAX UINT32_C(64)

typedef struct planb_search_hybrid_options {
    uint32_t size;
    uint32_t limit_per_source;
    uint32_t queue_capacity; /* Per provider, excluding the current provider page. */
    uint32_t content_timeout_ms; /* Total Recoll budget, zero if content is disabled. */
    uint64_t query_id; /* Caller-selected, nonzero. Returned on every event. */
    const planb_search_hybrid_source *sources;
    size_t source_count;
    const planb_search_query_options *filename;
    /* Optional. Set offset, limit and reserved to zero. */
    const planb_search_content_query_options *content;
} planb_search_hybrid_options;
#define PLANB_SEARCH_HYBRID_OPTIONS_V1_SIZE UINT32_C(56)

#define PLANB_SEARCH_HYBRID_INSERT UINT32_C(1)
#define PLANB_SEARCH_HYBRID_ENRICH UINT32_C(2)
#define PLANB_SEARCH_HYBRID_REORDER UINT32_C(3)
#define PLANB_SEARCH_HYBRID_ERROR UINT32_C(4)
#define PLANB_SEARCH_HYBRID_FINAL UINT32_C(5)
#define PLANB_SEARCH_HYBRID_FILENAME UINT32_C(1)
#define PLANB_SEARCH_HYBRID_CONTENT UINT32_C(2)

#define PLANB_SEARCH_HYBRID_DISABLED UINT32_C(0)
#define PLANB_SEARCH_HYBRID_RUNNING UINT32_C(1)
#define PLANB_SEARCH_HYBRID_COMPLETE UINT32_C(2)
#define PLANB_SEARCH_HYBRID_LIMITED UINT32_C(3)
#define PLANB_SEARCH_HYBRID_FAILED UINT32_C(4)

typedef struct planb_search_hybrid_health {
    uint32_t state;
    uint32_t candidates;
    planb_search_status status; /* First provider error, or OK. */
} planb_search_hybrid_health;

/* Callback-free, caller-owned event. Positions are zero-based. INSERT supplies
 * the current position. ENRICH updates the same row at its current position.
 * REORDER moves it from previous_position to position. FINAL supplies health. */
typedef struct planb_search_hybrid_event_info {
    uint32_t size;
    uint32_t type;
    uint64_t query_id;
    uint64_t anchor; /* Stable for the life of this query; zero for ERROR and FINAL. */
    uint64_t root_id;
    uint64_t generation;
    uint32_t sources; /* Row source flags, or the provider reporting an error. */
    uint32_t kind;
    uint32_t position;
    uint32_t previous_position;
    uint32_t exact_filename;
    uint32_t reserved;
    planb_search_status status; /* Non-OK for ERROR. */
    planb_search_hybrid_health filename_health;
    planb_search_hybrid_health content_health;
    const uint16_t *basename;
    size_t basename_units;
    const uint16_t *path; /* Root-relative. */
    size_t path_units;
    planb_search_content_hit content; /* Borrowed metadata; URL is NULL if absent. */
} planb_search_hybrid_event_info;
#define PLANB_SEARCH_HYBRID_EVENT_INFO_V1_SIZE UINT32_C(272)

/* Root snapshots and option text are retained by the query. A PARTIAL root
 * can supply results and reports its coverage in the event stream. */
PLANB_SEARCH_API planb_search_status planb_search_hybrid_open(
    const planb_search_hybrid_options *options, planb_search_hybrid_query **out);
/* Single reader. Zero timeout polls. OK with NULL after FINAL means EOF. */
PLANB_SEARCH_API planb_search_status planb_search_hybrid_next(planb_search_hybrid_query *query,
    uint32_t timeout_ms, planb_search_hybrid_event **out);
/* Permanent cancellation. May overlap next; wait for API calls before release. */
PLANB_SEARCH_API void planb_search_hybrid_cancel(planb_search_hybrid_query *query);
PLANB_SEARCH_API void planb_search_hybrid_release(planb_search_hybrid_query *query);
/* Event views stay valid until event release, including after query release. */
PLANB_SEARCH_API planb_search_status planb_search_hybrid_event_get(
    const planb_search_hybrid_event *event, planb_search_hybrid_event_info *out);
PLANB_SEARCH_API void planb_search_hybrid_event_release(planb_search_hybrid_event *event);

#ifdef __cplusplus
}
#endif

#endif
