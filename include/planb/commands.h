// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef PLANB_COMMANDS_H
#define PLANB_COMMANDS_H

#include <planb/llm.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PLANB_LLM_QUERY_MAX_BYTES 1024

typedef struct planb_llm_query_parser planb_llm_query_parser;
typedef struct planb_llm_query_proposal planb_llm_query_proposal;

typedef enum planb_llm_query_disposition {
    PLANB_LLM_QUERY_READY = 1,
    PLANB_LLM_QUERY_CLARIFY,
    PLANB_LLM_QUERY_LITERAL_FALLBACK
} planb_llm_query_disposition;

typedef enum planb_llm_query_reason {
    PLANB_LLM_QUERY_INTERPRETED = 0,
    PLANB_LLM_QUERY_UNSUPPORTED,
    PLANB_LLM_QUERY_UNAVAILABLE,
    PLANB_LLM_QUERY_TIMEOUT,
    PLANB_LLM_QUERY_UNCONFIRMED,
    PLANB_LLM_QUERY_BUSY,
    PLANB_LLM_QUERY_INFERENCE_FAILED
} planb_llm_query_reason;

typedef struct planb_llm_query_options {
    size_t size;
    planb_llm_utf8 text;
    planb_llm_utf8 locale;          /* en-US, de-DE, fr-FR, it-IT */
    planb_llm_utf8 reference_date;  /* Local calendar date, YYYY-MM-DD. */
    planb_llm_utf8 timezone;        /* UTC or a signed HH:MM offset. */
    uint32_t timeout_ms;           /* 0 selects 30000 ms. Maximum 60000. */
} planb_llm_query_options;

typedef struct planb_llm_query_condition {
    planb_llm_utf8 field;
    planb_llm_utf8 value;
} planb_llm_query_condition;

typedef struct planb_llm_query_view {
    size_t size;
    uint32_t disposition;
    uint32_t reason;
    const planb_llm_query_condition* conditions;
    size_t count;
    planb_llm_utf8 original_literal;
} planb_llm_query_view;

/* Explicit offline CPU GGUF opt-in. A null model_path selects the verified
   local registry/cache. Non-null paths must be absolute UTF-8. */
planb_llm_status planb_llm_query_parser_open(const char* model_path, const planb_llm_cancel* cancel,
                                           planb_llm_query_parser** result);
void planb_llm_query_parser_destroy(planb_llm_query_parser* parser);
planb_llm_status planb_llm_query_parser_info(const planb_llm_query_parser* parser,
                                           planb_llm_provider_info* result);

/* Null parser represents disabled or unavailable inference. No filesystem
   operations are initiated by query text or returned proposal. Preview READY
   through the search SDK with origin PROPOSED and date order ISO. CLARIFY
   carries no conditions and requires caller input. LITERAL_FALLBACK carries
   no conditions and preserves the exact original for optional literal search.
   Never execute a proposal directly. Concurrent work on one parser yields a
   BUSY fallback. Wait for calls to return before destroying the parser or
   cancellation handle. */
planb_llm_status planb_llm_query_propose(const planb_llm_query_parser* parser,
    const planb_llm_query_options* options, const planb_llm_cancel* cancel,
    planb_llm_query_proposal** result);
/* All views remain valid until proposal destruction. Initialize size. */
planb_llm_status planb_llm_query_proposal_view(const planb_llm_query_proposal* proposal,
                                             planb_llm_query_view* result);
void planb_llm_query_proposal_destroy(planb_llm_query_proposal* proposal);

#ifdef __cplusplus
}
#endif
#endif
