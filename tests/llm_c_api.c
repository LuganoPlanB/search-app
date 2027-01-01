// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <planb/commands.h>

#include <math.h>
#include <string.h>

static int installed_embedding(const char* runtime, const char* model) {
    planb_llm_embedder* embedder = NULL;
    if (planb_llm_embedder_open(PLANB_LLM_E5_INT8, runtime, model, NULL, &embedder) != PLANB_LLM_OK)
        return 1;

    const planb_llm_text query = {"station lockers", 15, PLANB_LLM_QUERY};
    float vector[PLANB_LLM_EMBEDDING_DIMENSIONS];
    for (size_t i = 0; i < PLANB_LLM_EMBEDDING_DIMENSIONS; ++i)
        vector[i] = -9.0f;
    const planb_llm_status invalid = planb_llm_embed(embedder, &query, 1, NULL, vector, 1);
    planb_llm_cancel* cancel = NULL;
    const planb_llm_status created = planb_llm_cancel_create(&cancel);
    planb_llm_cancel_request(cancel);
    const planb_llm_status stopped = planb_llm_embed(embedder, &query, 1, cancel,
        vector, PLANB_LLM_EMBEDDING_DIMENSIONS);
    planb_llm_cancel_destroy(cancel);
    int preserved = 1;
    for (size_t i = 0; i < PLANB_LLM_EMBEDDING_DIMENSIONS; ++i)
        preserved &= vector[i] == -9.0f;
    const planb_llm_status embedded = planb_llm_embed(embedder, &query, 1, NULL,
        vector, PLANB_LLM_EMBEDDING_DIMENSIONS);
    planb_llm_embedder_destroy(embedder);
    double norm = 0.0;
    for (size_t i = 0; i < PLANB_LLM_EMBEDDING_DIMENSIONS; ++i)
        norm += (double)vector[i] * vector[i];
    return !(created == PLANB_LLM_OK && invalid == PLANB_LLM_INVALID_ARGUMENT &&
        stopped == PLANB_LLM_CANCELLED && preserved && embedded == PLANB_LLM_OK &&
        norm > 0.99999 && norm < 1.00001);
}

static int installed_reranking(const char* runtime, const char* model) {
    planb_llm_reranker* reranker = NULL;
    const planb_llm_session_options options = {sizeof(options), PLANB_LLM_ONNX_HARDWARE, NULL, 0, 0};
    if (planb_llm_reranker_open_with_options(runtime, model, &options, NULL, &reranker) != PLANB_LLM_OK)
        return 1;
    planb_llm_selection selected = {0};
    const planb_llm_status selection = planb_llm_reranker_selection(reranker, &selected);
    const int fallback = selection == PLANB_LLM_OK && selected.requested == PLANB_LLM_ONNX_HARDWARE &&
        selected.device == PLANB_LLM_DEVICE_CPU && selected.placement == PLANB_LLM_PLACEMENT_CPU &&
        !selected.run_succeeded &&
        (selected.reason == PLANB_LLM_NO_INSTALLED_PROVIDER || selected.reason == PLANB_LLM_UNSUPPORTED_PLATFORM);

    const planb_llm_utf8 query = {"Where is the station?", sizeof("Where is the station?") - 1};
    const planb_llm_utf8 passages[] = {{"The station is on Oak Street.", sizeof("The station is on Oak Street.") - 1},
        {"The kitchen needs paint.", sizeof("The kitchen needs paint.") - 1}};
    float logits[] = {1000.0f, 1000.0f};
    const planb_llm_status invalid = planb_llm_rerank(reranker, query, passages, 2, NULL, logits, 1);
    planb_llm_cancel* cancel = NULL;
    const planb_llm_status created = planb_llm_cancel_create(&cancel);
    planb_llm_cancel_request(cancel);
    const planb_llm_status stopped = planb_llm_rerank(reranker, query, passages, 2, cancel, logits, 2);
    planb_llm_cancel_destroy(cancel);
    const int preserved = logits[0] == 1000.0f && logits[1] == 1000.0f;
    const planb_llm_status scored = planb_llm_rerank(reranker, query, passages, 2, NULL, logits, 2);
    const planb_llm_status ran = planb_llm_reranker_selection(reranker, &selected);
    planb_llm_reranker_destroy(reranker);
    return !(fallback && ran == PLANB_LLM_OK && selected.run_succeeded &&
        created == PLANB_LLM_OK && invalid == PLANB_LLM_INVALID_ARGUMENT &&
        stopped == PLANB_LLM_CANCELLED && preserved && scored == PLANB_LLM_OK &&
        isfinite(logits[0]) && isfinite(logits[1]) && logits[0] > logits[1]);
}

static int offline_query_fallback(void) {
    const char text[] = "Find PDF files except drafts";
    const planb_llm_query_options input = {sizeof(input), {text, sizeof(text) - 1},
        {"en-US", 5}, {"2026-03-01", 10}, {"UTC", 3}, 0};
    planb_llm_query_proposal* proposal = NULL;
    const planb_llm_status status = planb_llm_query_propose(NULL, &input, NULL, &proposal);
    planb_llm_query_view output = {0};
    output.size = sizeof(output);
    const planb_llm_status viewed = planb_llm_query_proposal_view(proposal, &output);
    const int ok = status == PLANB_LLM_OK && viewed == PLANB_LLM_OK &&
        output.disposition == PLANB_LLM_QUERY_LITERAL_FALLBACK && output.reason == PLANB_LLM_QUERY_UNAVAILABLE &&
        !output.conditions && !output.count && output.original_literal.bytes == sizeof(text) - 1 &&
        memcmp(output.original_literal.data, text, sizeof(text) - 1) == 0;
    planb_llm_query_proposal_destroy(proposal);
    return ok;
}

int main(int argc, char** argv) {
    if (argc == 4 && strcmp(argv[1], "rerank") == 0)
        return installed_reranking(argv[2], argv[3]);
    if (argc == 3)
        return installed_embedding(argv[1], argv[2]);
    if (argc != 1)
        return 1;
    planb_llm_cancel* cancel = NULL;
    planb_llm_embedder* embedder = NULL;
    planb_llm_reranker* reranker = NULL;
    if (PLANB_LLM_API_VERSION != 1 || PLANB_LLM_EMBEDDING_DIMENSIONS != 384 ||
        planb_llm_cancel_create(&cancel) != PLANB_LLM_OK || cancel == NULL)
        return 1;

    const planb_llm_status invalid = planb_llm_embedder_open(
        99, "unused", NULL, cancel, &embedder);
    const planb_llm_session_options truncated = {1, PLANB_LLM_CPU, NULL, 0, 0};
    const planb_llm_status invalid_options = planb_llm_embedder_open_with_options(
        PLANB_LLM_E5_INT8, "unused", NULL, &truncated, NULL, &embedder);
    planb_llm_cancel_request(cancel);
    const planb_llm_status stopped = planb_llm_embedder_open(
        PLANB_LLM_E5_INT8, "unused", NULL, cancel, &embedder);
    const planb_llm_status rerank_stopped = planb_llm_reranker_open("unused", NULL, cancel, &reranker);
    planb_llm_cancel_destroy(cancel);
    if (invalid != PLANB_LLM_INVALID_ARGUMENT || invalid_options != PLANB_LLM_INVALID_ARGUMENT ||
        stopped != PLANB_LLM_CANCELLED || embedder != NULL ||
        rerank_stopped != PLANB_LLM_CANCELLED || reranker != NULL ||
        planb_llm_embedder_info(NULL, NULL) != PLANB_LLM_INVALID_ARGUMENT ||
        strcmp(planb_llm_status_string(PLANB_LLM_CANCELLED), "Inference cancelled.") != 0)
        return 1;
    return offline_query_fallback() ? 0 : 1;
}
