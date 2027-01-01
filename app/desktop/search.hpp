// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "local_config.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace planb::app::desktop {

enum class ItemKind { all, files, folders };
enum class IndexState { no_folder, scanning, ready, partial, paused, denied, unavailable };

struct Condition {
    std::string field;
    std::string value;
    bool operator==(const Condition&) const = default;
};

struct FilterPreview {
    std::vector<Condition> conditions;
    std::string status;
    std::string summary;
    bool busy = false;
    bool ready = false;
};

struct FeatureStatus {
    std::string availability = "Off";
    std::string device;
    std::string detail;
};

struct LocalReport {
    FeatureStatus content;
    FeatureStatus embedding;
    FeatureStatus reranking;
    FeatureStatus filters;
    FeatureStatus speech;
    std::optional<uint64_t> index_bytes;
    std::optional<uint64_t> cache_bytes;
    std::string message;
    bool busy = false;
    bool transcribing = false;
    bool requested_hardware = false;
    bool requested_experimental_gpu = false;
};

struct Filter {
    std::string text;
    ItemKind kind = ItemKind::all;
    std::string extension;
    std::vector<Condition> conditions;
    bool operator==(const Filter&) const = default;
};

enum class EvidenceKind { document, semantic, transcript };

struct Evidence {
    EvidenceKind kind;
    std::string member;
    std::string excerpt;
    std::string location;
};

struct Match {
    uint64_t anchor;
    std::u16string locator;
    std::string path;
    std::string name;
    uint32_t kind;
    std::vector<Evidence> evidence;
};

struct SearchView {
    std::filesystem::path folder;
    IndexState index = IndexState::no_folder;
    uint64_t skipped = 0;
    bool has_snapshot = false;
    bool searching = false;
    bool limited = false;
    std::string error;
    LocalReport local;
    FilterPreview preview;
    std::shared_ptr<const std::vector<Match>> matches = std::make_shared<const std::vector<Match>>();
};

class WorkspaceSearch {
public:
    WorkspaceSearch();
    ~WorkspaceSearch();

    void choose(std::filesystem::path folder);
    void pause();
    void refresh();
    void search(Filter filter);
    void configure(LocalSettings settings, std::filesystem::path private_base);
    void propose_filters(std::string request);
    void cancel_proposal();
    void transcribe(std::u16string locator);
    void cancel_transcript();
    [[nodiscard]] SearchView view() const;

private:
    using Clock = std::chrono::steady_clock;
    void run(std::stop_token stop);

    mutable std::mutex mutex_;
    std::condition_variable_any wake_;
    SearchView view_;
    Filter filter_;
    LocalSettings settings_;
    std::filesystem::path private_base_;
    std::string proposal_request_;
    std::u16string transcript_request_;
    Clock::time_point query_after_{};
    uint64_t scope_ = 0;
    uint64_t scan_ = 0;
    uint64_t query_ = 0;
    uint64_t configuration_ = 0;
    uint64_t proposal_ = 0;
    uint64_t transcript_ = 0;
    std::jthread worker_;
};

} // namespace planb::app::desktop
