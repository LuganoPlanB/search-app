// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef PLANB_PREDICATES_H
#define PLANB_PREDICATES_H

#include <planb/semantic.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PLANB_SEARCH_PREDICATE_LITERAL UINT32_C(0)
#define PLANB_SEARCH_PREDICATE_PROPOSED UINT32_C(1)
#define PLANB_SEARCH_DATE_ISO UINT32_C(0)
#define PLANB_SEARCH_DATE_DMY UINT32_C(1)
#define PLANB_SEARCH_DATE_MDY UINT32_C(2)
#define PLANB_SEARCH_PREDICATE_READY UINT32_C(1)
#define PLANB_SEARCH_PREDICATE_LITERAL_FALLBACK UINT32_C(2)
#define PLANB_SEARCH_PREDICATE_BLOCKED UINT32_C(3)
#define PLANB_SEARCH_PREDICATE_MISSING UINT32_C(1)
#define PLANB_SEARCH_PREDICATE_UNKNOWN UINT32_C(2)
#define PLANB_SEARCH_PREDICATE_INVALID UINT32_C(3)
#define PLANB_SEARCH_PREDICATE_CONFLICT UINT32_C(4)
#define PLANB_SEARCH_PREDICATE_MAX UINT32_C(16)

typedef struct planb_search_predicates planb_search_predicates;

typedef struct planb_search_predicate {
    planb_search_utf8_view field;
    planb_search_utf8_view value;
} planb_search_predicate;

typedef struct planb_search_predicate_options {
    uint32_t size;
    uint32_t origin;
    uint32_t date_order;
    uint32_t reserved;
    const planb_search_predicate *conditions;
    size_t count;
    planb_search_utf8_view original_literal; /* Required to fall back from an empty proposal. */
} planb_search_predicate_options;

typedef struct planb_search_predicate_preview {
    uint32_t size;
    uint32_t disposition;
    uint32_t reason;
    uint32_t condition_index; /* UINT32_MAX for a whole-set issue. */
    planb_search_utf8_view interpreted;
} planb_search_predicate_preview;

/* Prepare and inspect typed conditions without loading a model or accessing
 * the filesystem. Approved fields are extension, kind, under, modified_from
 * and modified_through. Blocked conditions produce a preview handle with the
 * rejection reason and cannot be executed. */
PLANB_SEARCH_API planb_search_status planb_search_predicates_prepare(const planb_search_predicate_options *options,
    planb_search_predicates **out);
PLANB_SEARCH_API planb_search_status planb_search_predicates_preview(const planb_search_predicates *predicates,
    planb_search_predicate_preview *out);
PLANB_SEARCH_API void planb_search_predicates_release(planb_search_predicates *predicates);

/* Intersect ready predicates with the supplied query. A literal fallback is
 * allowed only if the base query already matches the original literal and
 * retains its selected roots, kind and extension. Fallback uses no AI.
 * The query owns the prepared conditions. Passing AI options opts in to the
 * same qualified joint mode as planb_search_hybrid_open_joint. */
PLANB_SEARCH_API planb_search_status planb_search_hybrid_open_predicates(const planb_search_hybrid_options *options,
    const planb_search_predicates *predicates, const planb_search_hybrid_ai_options *ai,
    planb_search_hybrid_query **out);

#ifdef __cplusplus
}
#endif
#endif
