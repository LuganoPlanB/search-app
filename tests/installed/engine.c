// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <planb/search.h>
#include <planb/semantic.h>
#include <planb/predicates.h>
#include <planb/media.h>

#include <stdio.h>

#define CHECK(expression) do { \
    if (!(expression)) { \
        fprintf(stderr, "line %d: %s\n", __LINE__, #expression); \
        return 1; \
    } \
} while (0)

int main(void) {
    CHECK(planb_search_get_abi_version() == PLANB_SEARCH_ABI_VERSION);

    planb_search_capabilities caps = {sizeof(uint32_t), 55, 66};
    CHECK(planb_search_get_capabilities(&caps).code == PLANB_SEARCH_INVALID_ARGUMENT);
    CHECK(caps.path_encoding == 55 && caps.flags == 66);
    caps.size = sizeof(caps);
    CHECK(planb_search_get_capabilities(&caps).code == PLANB_SEARCH_OK);
    CHECK((caps.flags & PLANB_SEARCH_CAP_FOLDER) != 0);
    CHECK((caps.flags & PLANB_SEARCH_CAP_HYBRID) != 0);

    planb_search_engine *engine = NULL;
    planb_search_engine_options options = {sizeof(uint32_t), PLANB_SEARCH_ABI_VERSION, 0, 0};
    CHECK(planb_search_engine_open(&options, &engine).code == PLANB_SEARCH_INVALID_ARGUMENT);
    CHECK(engine == NULL);
    options.size = sizeof(options);
    options.abi_version = PLANB_SEARCH_ABI_VERSION + 1;
    CHECK(planb_search_engine_open(&options, &engine).code == PLANB_SEARCH_ABI_MISMATCH);
    CHECK(engine == NULL);
    options.abi_version = PLANB_SEARCH_ABI_VERSION;
    options.required_capabilities = UINT64_C(1) << 63;
    CHECK(planb_search_engine_open(&options, &engine).code == PLANB_SEARCH_UNSUPPORTED);
    CHECK(engine == NULL);
    options.required_capabilities = PLANB_SEARCH_CAP_FOLDER;
    options.reserved = 1;
    CHECK(planb_search_engine_open(&options, &engine).code == PLANB_SEARCH_INVALID_ARGUMENT);
    CHECK(engine == NULL);
    options.reserved = 0;
    CHECK(planb_search_engine_open(&options, &engine).code == PLANB_SEARCH_OK);
    CHECK(engine != NULL);

    planb_search_root *root = NULL;
    const uint16_t invalid_path[] = {'A', 0, 'B'};
    planb_search_root_options folder = {sizeof(uint32_t), PLANB_SEARCH_ROOT_FOLDER, invalid_path, 3,
                                        NULL, NULL};
    CHECK(planb_search_root_open(engine, &folder, &root).code == PLANB_SEARCH_INVALID_ARGUMENT);
    CHECK(root == NULL);
    folder.size = sizeof(folder);
    folder.kind = 0;
    CHECK(planb_search_root_open(engine, &folder, &root).code == PLANB_SEARCH_UNSUPPORTED);
    CHECK(root == NULL);
    folder.kind = PLANB_SEARCH_ROOT_FOLDER;
    planb_search_status failed = planb_search_root_open(engine, &folder, &root);
    CHECK(failed.code == PLANB_SEARCH_INVALID_ARGUMENT);
    CHECK(failed.domain == PLANB_SEARCH_DOMAIN_FFSSW && failed.detail != 0);
    CHECK(root == NULL);

    planb_search_engine_shutdown(engine);
    planb_search_engine_shutdown(engine);
    CHECK(planb_search_root_open(engine, &folder, &root).code == PLANB_SEARCH_SHUTDOWN);
    CHECK(root == NULL);
    planb_search_engine_release(engine);
    planb_search_engine_release(NULL);
    planb_search_root_release(NULL);
    planb_search_query_release(NULL);
    planb_search_hybrid_query *hybrid = NULL;
    planb_search_hybrid_event *event = NULL;
    CHECK(planb_search_hybrid_open(NULL, &hybrid).code == PLANB_SEARCH_INVALID_ARGUMENT && !hybrid);
    CHECK(planb_search_hybrid_next(hybrid, 0, &event).code == PLANB_SEARCH_INVALID_ARGUMENT && !event);
    CHECK(planb_search_hybrid_event_get(event, NULL).code == PLANB_SEARCH_INVALID_ARGUMENT);
    planb_search_hybrid_cancel(hybrid);
    planb_search_hybrid_release(hybrid);
    planb_search_hybrid_event_release(event);
    planb_search_semantic *semantic = NULL;
    CHECK(planb_search_semantic_open(NULL, NULL, &semantic).code == PLANB_SEARCH_INVALID_ARGUMENT);
    CHECK(!semantic);
    planb_search_semantic_release(semantic);
    CHECK(planb_search_semantic_purge_directory(NULL).code == PLANB_SEARCH_INVALID_ARGUMENT);
    CHECK(planb_search_hybrid_open_ai(NULL, NULL, &hybrid).code == PLANB_SEARCH_INVALID_ARGUMENT);
    CHECK(planb_search_hybrid_open_joint(NULL, NULL, &hybrid).code == PLANB_SEARCH_INVALID_ARGUMENT);
    CHECK(planb_search_hybrid_event_get_ai(NULL, NULL).code == PLANB_SEARCH_INVALID_ARGUMENT);
    planb_search_predicates *predicates = NULL;
    CHECK(planb_search_predicates_prepare(NULL, &predicates).code == PLANB_SEARCH_INVALID_ARGUMENT && !predicates);
    CHECK(planb_search_predicates_preview(NULL, NULL).code == PLANB_SEARCH_INVALID_ARGUMENT);
    CHECK(planb_search_hybrid_open_predicates(NULL, NULL, NULL, &hybrid).code == PLANB_SEARCH_INVALID_ARGUMENT);
    planb_search_predicates_release(predicates);
    planb_search_media_capability media = {sizeof(media), 0, 0, {0}};
    CHECK(planb_search_media_probe(NULL, &media).code == PLANB_SEARCH_INVALID_ARGUMENT);
    CHECK(!media.flags && !media.release_version[0]);
    planb_search_media_index *media_index = NULL;
    planb_search_media_results *media_results = NULL;
    planb_search_media_hit media_hit = {sizeof(media_hit), 0, {{0}, {0}}, 0, 0, {0}};
    const planb_search_utf8_view no_text = {NULL, 0};
    CHECK(planb_search_media_index_open(NULL, &media_index).code == PLANB_SEARCH_INVALID_ARGUMENT && !media_index);
    CHECK(planb_search_media_transcribe(NULL, NULL, NULL, NULL).code == PLANB_SEARCH_INVALID_ARGUMENT);
    CHECK(planb_search_media_index_remove(NULL, no_text).code == PLANB_SEARCH_INVALID_ARGUMENT);
    CHECK(planb_search_media_query(NULL, no_text, 1, &media_results).code == PLANB_SEARCH_INVALID_ARGUMENT &&
        !media_results);
    CHECK(planb_search_media_results_count(media_results) == 0);
    CHECK(planb_search_media_results_hit(NULL, 0, &media_hit).code == PLANB_SEARCH_INVALID_ARGUMENT);
    planb_search_media_results_release(media_results);
    planb_search_media_index_release(media_index);
    return 0;
}
