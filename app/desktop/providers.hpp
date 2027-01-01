// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "search.hpp"

#include <planb/predicates.h>
#include <planb/search.hpp>

namespace planb::app::desktop {

using Cancelled = std::function<bool()>;
using Hybrid = std::unique_ptr<planb_search_hybrid_query, decltype(&planb_search_hybrid_release)>;

FeatureStatus onnx_status(const planb_llm_selection& selection);
FilterPreview inspect_conditions(const std::vector<Condition>& conditions);
FilterPreview inspect_filters(const Filter& filter);
Evidence content_evidence(const planb_search_content_hit& hit);
std::string cue_time(uint64_t milliseconds);

class Providers {
public:
    Providers();
    ~Providers();

    void refresh(const LocalSettings& settings, const std::filesystem::path& private_base,
        const std::filesystem::path& folder, const search::root* inventory, const Cancelled& cancelled);
    [[nodiscard]] LocalReport report() const;
    [[nodiscard]] Hybrid query(const search::root& root, const Filter& filter, uint64_t id);
    void query_completed(const planb_search_hybrid_event_info& final,
        const planb_search_hybrid_ai_event_info& ai);
    void append_transcripts(const Filter& filter, std::vector<Match>& rows, const Cancelled& cancelled);
    [[nodiscard]] FilterPreview propose(std::string_view text, const Cancelled& cancelled);
    void transcribe(std::u16string_view locator, const Cancelled& cancelled);

private:
    struct Impl;
    std::unique_ptr<Impl> data_;
};

} // namespace planb::app::desktop
