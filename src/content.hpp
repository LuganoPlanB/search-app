// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <planb/search.h>

#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <vector>

#include "sync_state.hpp"

#ifdef _WIN32
#include <libffssw.h>
#endif

namespace planb::content {

constexpr planb_search_status status(planb_search_code code, uint32_t domain = PLANB_SEARCH_DOMAIN_SDK,
                                    int32_t detail = 0) noexcept {
    return {code, domain, detail, 0};
}

template <typename Options>
bool read_options(const Options *options, Options &input) noexcept {
    uint32_t size = 0;
    if (options)
        std::memcpy(&size, options, sizeof(size));
    if (size < sizeof(input))
        return false;
    std::memcpy(&input, options, sizeof(input));
    return true;
}

template <typename Operation>
planb_search_status boundary(Operation operation) noexcept {
    try {
        return operation();
    } catch (const std::bad_alloc &) {
        return status(PLANB_SEARCH_OUT_OF_MEMORY);
    } catch (const std::filesystem::filesystem_error &) {
        return status(PLANB_SEARCH_IO_ERROR);
    } catch (...) {
        return status(PLANB_SEARCH_INTERNAL_ERROR);
    }
}

#ifdef _WIN32
struct CloseHandle {
    void operator()(void *handle) const noexcept;
};
using Handle = std::unique_ptr<void, CloseHandle>;
#endif

} // namespace planb::content

struct planb_search_content {
#ifdef _WIN32
    std::filesystem::path bundle;
    std::filesystem::path profile;
    planb::content::Handle profile_lock;
    std::mutex operation;
    std::unique_ptr<ffssw_index, decltype(&ffssw_index_release)> live_index{nullptr, ffssw_index_release};
    std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)> live_inventory{nullptr, ffssw_query_release};
#endif
};

namespace planb::content {

#ifdef _WIN32
struct ProcessOutput {
    uint32_t exit_code = 0;
    std::string text;
};

planb_search_status open_windows(const planb_search_content_options &options,
                                 planb_search_content **out);
planb_search_status validate_bundle(const std::filesystem::path &bundle);
planb_search_status index_windows(const planb_search_content &content,
    const planb_search_content_file *files, size_t count, const planb_search_content_run &run);
planb_search_status sync_windows(planb_search_content &content,
    const planb_search_content_sync_options &options, const planb_search_content_run &run,
    planb_search_content_sync_info &out);
std::optional<SyncState> load_sync_state(const planb_search_content &content);
bool sync_hit_visible(const SyncState &state, std::string_view url);
std::filesystem::path local_file_url_path(std::string_view url);
planb_search_status apply_sync_batch(const planb_search_content &content,
    const std::vector<std::filesystem::path> &paths, bool remove, const planb_search_content_run &run,
    std::vector<bool> &succeeded);
bool path_within(const std::filesystem::path &parent, const std::filesystem::path &child);
planb_search_status query_windows(const planb_search_content &content, const std::string &text,
    const planb_search_content_query_options &options, const planb_search_content_run &run,
    ProcessOutput &output);
planb_search_status run_process(const planb_search_content &content,
    const std::filesystem::path &executable, const std::vector<std::wstring> &arguments,
    const planb_search_content_run &run, ProcessOutput &output);
#endif

} // namespace planb::content
