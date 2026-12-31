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

#define PLANB_SEARCH_DOMAIN_SDK UINT32_C(0)
#define PLANB_SEARCH_DOMAIN_FFSSW UINT32_C(1)
typedef struct planb_search_status {
    planb_search_code code; /* Stable SDK result code. */
    uint32_t domain;       /* Domain of detail. */
    int32_t detail;        /* Provider code for diagnostics, zero for the SDK. */
    uint32_t reserved;
} planb_search_status;

#define PLANB_SEARCH_CAP_FOLDER UINT64_C(1)
#define PLANB_SEARCH_CAP_REGEX UINT64_C(2)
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

#ifdef __cplusplus
}
#endif

#endif
