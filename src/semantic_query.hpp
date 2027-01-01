// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <planb/semantic.h>

namespace planb::semantic {

// Joint retrieval qualifies exactly the pinned L7 INT8 embedding model.
// Check the model on the same immutable generation used for inference.
planb_search_status query_int8(const planb_search_semantic *index, planb_search_utf8_view query,
    uint32_t limit, const planb_llm_cancel *cancel, planb_search_semantic_results **out);

} // namespace planb::semantic
