#pragma once

#include "hybrid_progress.hpp"

#include <libffssw.h>

namespace planb::hybrid {

struct RootSnapshot {
    std::shared_ptr<ffssw_index> index;
    planb_search_query_info info;
    std::u16string absolute_path;
};

struct SourceRoot {
    RootSnapshot root;
    planb_search_content *content;
};

struct FilenameOptions {
    uint32_t flags;
    std::vector<uint16_t> term;
    std::vector<uint16_t> extension;
    [[nodiscard]] planb_search_query_options get() const noexcept;
};

struct ContentOptions {
    uint32_t mode;
    uint32_t location_kind;
    uint32_t timeout_ms;
    std::string term;
};

using Cursor = std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)>;

[[nodiscard]] planb_search_status retain_root(const planb_search_root &root, RootSnapshot &out);
[[nodiscard]] planb_search_status open_cursor(const ffssw_index *index,
    const planb_search_query_options &options, Cursor &out);
[[nodiscard]] planb_search_status translate_provider(ffssw_status detail) noexcept;
[[nodiscard]] std::u16string canonical_root_path(const uint16_t *path, size_t units);
void run_filename(const std::vector<SourceRoot> &roots, const FilenameOptions &options,
    uint32_t limit, Progressive::Writer &writer);
void run_content(const std::vector<SourceRoot> &roots, const ContentOptions &options,
    uint32_t limit, Progressive::Writer &writer);

} // namespace planb::hybrid
