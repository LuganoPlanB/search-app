// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <planb/search.h>

#include <inttypes.h>
#include <stdio.h>

int main(void) {
    planb_search_capabilities capabilities = {sizeof(capabilities), 0, 0};
    if (planb_search_get_abi_version() != PLANB_SEARCH_ABI_VERSION ||
        planb_search_get_capabilities(&capabilities).code != PLANB_SEARCH_OK) {
        fputs("Incompatible Search SDK\n", stderr);
        return 1;
    }

    const planb_search_engine_options options = {
        sizeof(options), PLANB_SEARCH_ABI_VERSION, PLANB_SEARCH_CAP_FOLDER, 0
    };
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        planb_search_engine *first = NULL;
        planb_search_engine *second = NULL;
        const planb_search_status a = planb_search_engine_open(&options, &first);
        const planb_search_status b = planb_search_engine_open(&options, &second);
        if (a.code != PLANB_SEARCH_OK || b.code != PLANB_SEARCH_OK || first == second) {
            fprintf(stderr, "Cannot open separate engines (%" PRId32 ", %" PRId32 ")\n", a.code, b.code);
            if (second != first)
                planb_search_engine_release(second);
            planb_search_engine_release(first);
            return 1;
        }

        planb_search_engine_shutdown(first);
        const planb_search_root_options invalid_path = {
            sizeof(invalid_path), PLANB_SEARCH_ROOT_FOLDER, NULL, 0, NULL, NULL
        };
        planb_search_root *root = NULL;
        const planb_search_status closed = planb_search_root_open(first, &invalid_path, &root);
        const planb_search_status active = planb_search_root_open(second, &invalid_path, &root);
        planb_search_root_release(root);
        planb_search_engine_release(second);
        planb_search_engine_release(first);
        if (closed.code != PLANB_SEARCH_SHUTDOWN || active.code != PLANB_SEARCH_INVALID_ARGUMENT) {
            fputs("Engine shutdown affected another engine\n", stderr);
            return 1;
        }
    }
    puts("Search ABI and independent startup verified");
    return 0;
}
