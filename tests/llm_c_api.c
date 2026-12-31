#include <planb/llm.h>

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
    if (planb_llm_reranker_open(runtime, model, NULL, &reranker) != PLANB_LLM_OK)
        return 1;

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
    planb_llm_reranker_destroy(reranker);
    return !(created == PLANB_LLM_OK && invalid == PLANB_LLM_INVALID_ARGUMENT &&
        stopped == PLANB_LLM_CANCELLED && preserved && scored == PLANB_LLM_OK &&
        isfinite(logits[0]) && isfinite(logits[1]) && logits[0] > logits[1]);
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
    planb_llm_cancel_request(cancel);
    const planb_llm_status stopped = planb_llm_embedder_open(
        PLANB_LLM_E5_INT8, "unused", NULL, cancel, &embedder);
    const planb_llm_status rerank_stopped = planb_llm_reranker_open("unused", NULL, cancel, &reranker);
    planb_llm_cancel_destroy(cancel);
    if (invalid != PLANB_LLM_INVALID_ARGUMENT || stopped != PLANB_LLM_CANCELLED || embedder != NULL ||
        rerank_stopped != PLANB_LLM_CANCELLED || reranker != NULL ||
        planb_llm_embedder_info(NULL, NULL) != PLANB_LLM_INVALID_ARGUMENT ||
        strcmp(planb_llm_status_string(PLANB_LLM_CANCELLED), "Inference cancelled.") != 0)
        return 1;
    return 0;
}
