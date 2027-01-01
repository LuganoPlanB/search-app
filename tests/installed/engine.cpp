// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <planb/search.h>
#include <planb/search.hpp>
#include <planb/media.h>

#include <array>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#define CHECK(expression) do { \
    if (!(expression)) { \
        std::fprintf(stderr, "line %d: %s\n", __LINE__, #expression); \
        return 1; \
    } \
} while (false)

namespace {

int cancel(void *context) {
    ++*static_cast<int *>(context);
    return 1;
}

} // namespace

int main() {
    struct ExtendedCapabilities {
        planb_search_capabilities base;
        uint64_t tail;
    } caps{{sizeof(caps), 0, 0}, 84};
    CHECK(planb_search_get_capabilities(&caps.base).code == PLANB_SEARCH_OK);
    CHECK(caps.base.size == PLANB_SEARCH_CAPABILITIES_V1_SIZE && caps.tail == 84);
    CHECK(bool(caps.base.flags & PLANB_SEARCH_CAP_REGEX) == bool(PLANB_TEST_EXPECT_REGEX));
#ifdef _WIN32
    CHECK(caps.base.path_encoding == PLANB_SEARCH_PATH_WINDOWS_UTF16);
#else
    CHECK(caps.base.path_encoding == PLANB_SEARCH_PATH_LINUX_ESCAPED_UTF16);
#endif

    struct ExtendedOptions {
        planb_search_engine_options base;
        uint64_t tail;
    } options{{sizeof(options), PLANB_SEARCH_ABI_VERSION, PLANB_SEARCH_CAP_FOLDER, 0}, 123};
    planb_search_engine *raw_engine = nullptr;
    CHECK(planb_search_engine_open(&options.base, &raw_engine).code == PLANB_SEARCH_OK);
    CHECK(options.tail == 123 && raw_engine);
    std::unique_ptr<planb_search_engine, decltype(&planb_search_engine_release)>
        engine(raw_engine, planb_search_engine_release);

    const auto path_text = std::filesystem::current_path().u16string();
    const std::vector<uint16_t> path(path_text.begin(), path_text.end());
    int calls = 0;
    planb_search_root_options folder{sizeof(folder), PLANB_SEARCH_ROOT_FOLDER,
        path.data(), path.size(), cancel, &calls};
    planb_search_root *raw_root = nullptr;
    CHECK(planb_search_root_open(engine.get(), &folder, &raw_root).code == PLANB_SEARCH_CANCELLED);
    CHECK(raw_root == nullptr && calls > 0);
    folder.cancel = nullptr;
    folder.context = nullptr;
    CHECK(planb_search_root_open(engine.get(), &folder, &raw_root).code == PLANB_SEARCH_OK);
    CHECK(raw_root != nullptr);
    std::unique_ptr<planb_search_root, decltype(&planb_search_root_release)>
        root(raw_root, planb_search_root_release);

    const uint16_t pattern[] = {'.', '*'};
    planb_search_query_options regex{sizeof(regex), PLANB_SEARCH_QUERY_REGEX, pattern, 2, nullptr, 0};
    planb_search_query *raw_regex = nullptr;
    const auto regex_status = planb_search_query_open(root.get(), &regex, &raw_regex);
    if (PLANB_TEST_EXPECT_REGEX) {
        CHECK(regex_status.code == PLANB_SEARCH_OK && raw_regex);
        planb_search_query_release(raw_regex);
    } else {
        CHECK(regex_status.code == PLANB_SEARCH_UNSUPPORTED && !raw_regex);
    }

    const uint16_t term[] = {'c', 'm', 'a', 'k', 'e'};
    planb_search_query_options q{sizeof(uint32_t), 0, term, 5, nullptr, 0};
    planb_search_query *raw_query = nullptr;
    CHECK(planb_search_query_open(root.get(), &q, &raw_query).code == PLANB_SEARCH_INVALID_ARGUMENT);
    CHECK(raw_query == nullptr);
    q.size = sizeof(q);
    CHECK(planb_search_query_open(root.get(), &q, &raw_query).code == PLANB_SEARCH_OK);
    CHECK(raw_query != nullptr);
    std::unique_ptr<planb_search_query, decltype(&planb_search_query_release)>
        query(raw_query, planb_search_query_release);

    engine.reset();
    CHECK(planb_search_query_open(root.get(), &q, &raw_query).code == PLANB_SEARCH_SHUTDOWN);
    CHECK(raw_query == nullptr);
    root.reset();
    query.reset();

    // The installed C++20 wrapper owns each handle and a query pins its snapshot.
    const auto pinned = [&] {
        const auto owner = planb::search::engine::open(PLANB_SEARCH_CAP_FOLDER);
        const auto source = planb::search::root::open(owner, folder);
        const uint16_t name[] = {'C', 'M', 'a', 'k', 'e', 'C', 'a', 'c', 'h', 'e', '.', 't', 'x', 't'};
        const planb_search_query_options exact{
            sizeof(exact), PLANB_SEARCH_QUERY_WILDCARD, name, std::size(name), nullptr, 0};
        return planb::search::query::open(source, exact);
    }();
    const auto info = pinned.info();
    CHECK(info.root_id != 0 && info.skipped == 0);
    std::array<planb_search_hit, 1> buffer{};
    const auto hits = pinned.next(buffer);
    CHECK(hits.size() == 1 && hits[0].kind == PLANB_SEARCH_KIND_FILE);
    CHECK(pinned.name(hits[0].id) == u"CMakeCache.txt");
    CHECK(pinned.path(hits[0].id) == u"CMakeCache.txt");
    CHECK(pinned.next(buffer).empty());

    const auto hybrid = [&] {
        const auto owner = planb::search::engine::open(PLANB_SEARCH_CAP_HYBRID);
        const auto source = planb::search::root::open(owner, folder);
        const planb_search_hybrid_source selected{source.get(), nullptr};
        const uint16_t name[] = {'C', 'M', 'a', 'k', 'e', 'C', 'a', 'c', 'h', 'e', '.', 't', 'x', 't'};
        const planb_search_query_options literal{sizeof(literal), 0, name, std::size(name), nullptr, 0};
        const planb_search_hybrid_options options{PLANB_SEARCH_HYBRID_OPTIONS_V1_SIZE,
            1, 1, 0, 97, &selected, 1, &literal, nullptr};
        return planb::search::hybrid_query::open(options);
    }();
    const auto hybrid_event = hybrid.next(5000);
    const auto row = hybrid_event.info();
    CHECK(row.type == PLANB_SEARCH_HYBRID_INSERT && row.query_id == 97 && row.exact_filename);
    CHECK(row.sources == PLANB_SEARCH_HYBRID_FILENAME && row.anchor != 0);
    CHECK(std::u16string(row.path, row.path + row.path_units) == u"CMakeCache.txt");
    CHECK(hybrid.next(5000).info().type == PLANB_SEARCH_HYBRID_FINAL);
    CHECK(!hybrid.next(0));

    const auto media_parent = std::filesystem::current_path();
    const auto media_watch = media_parent / "media-consumer-watched";
    const auto media_profile = media_parent / "media-consumer-private";
    std::filesystem::create_directories(media_watch);
    const auto watch_utf8 = media_watch.u8string();
    const auto profile_utf8 = media_profile.u8string();
    const std::string profile_text(profile_utf8.begin(), profile_utf8.end());
    const planb_search_utf8_view watch_path{reinterpret_cast<const char*>(watch_utf8.data()), watch_utf8.size()};
    const planb_search_media_index_options media_options{sizeof(media_options), 0, profile_text.c_str(),
        &watch_path, 1, [](void*, const planb_search_media_source*) { return 0; }, nullptr};
    planb_search_media_index *raw_media = nullptr;
    CHECK(planb_search_media_index_open(&media_options, &raw_media).code == PLANB_SEARCH_OK && raw_media);
    std::unique_ptr<planb_search_media_index, decltype(&planb_search_media_index_release)>
        media(raw_media, planb_search_media_index_release);
    planb_search_media_results *raw_results = nullptr;
    CHECK(planb_search_media_query(media.get(), {"absent", 6}, 4, &raw_results).code == PLANB_SEARCH_OK &&
        raw_results);
    std::unique_ptr<planb_search_media_results, decltype(&planb_search_media_results_release)>
        results(raw_results, planb_search_media_results_release);
    CHECK(planb_search_media_results_count(results.get()) == 0);
    results.reset();
    media.reset();
    std::filesystem::remove_all(media_profile);
    std::filesystem::remove(media_watch);
    return 0;
}
