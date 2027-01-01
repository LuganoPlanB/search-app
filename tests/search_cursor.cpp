// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <planb/search.hpp>
#include <libffssw.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <mutex>
#include <string_view>

namespace {

namespace fs = std::filesystem;
namespace sdk = planb::search;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

#define CHECK(expression) do { \
    if (!(expression)) \
        throw std::runtime_error(std::string("line ") + std::to_string(__LINE__) + ": " #expression); \
} while (false)

std::vector<uint16_t> units(std::u16string_view text) {
    return {text.begin(), text.end()};
}

class Fixture {
public:
    explicit Fixture(std::string_view mode) : directory_(fs::current_path() /
        ("cursor-fixture-" + std::string(mode) + "-" +
            std::to_string(Clock::now().time_since_epoch().count()))) {
        CHECK(fs::create_directory(directory_));
        try {
            CHECK(fs::create_directory(directory_ / "docs"));
            CHECK(fs::create_directory(directory_ / "other"));
            file("docs/needle.txt");
            file("other/needle.txt");
            file("docs/needle.txt.backup");
            file("other/replacement.bin");
            file(fs::path(u8"R\u00e9sum\u00e9-\u6771\u4eac.txt"));
#ifndef _WIN32
            file(fs::path(std::string("byte-") + char(0xff) + ".txt"));
#endif
            for (int i = 0; i < 512; ++i)
                file(fs::path("other/item-" + std::to_string(i) + ".bin"));
        } catch (...) {
            cleanup();
            throw;
        }
    }

    ~Fixture() { cleanup(); }
    Fixture(const Fixture &) = delete;
    Fixture &operator=(const Fixture &) = delete;
    [[nodiscard]] std::vector<uint16_t> path() const { return units(directory_.u16string()); }

private:
    void file(const fs::path &relative) const {
        std::ofstream stream(directory_ / relative, std::ios::binary);
        CHECK(stream);
        stream.close();
        CHECK(stream);
    }

    void cleanup() const noexcept {
        std::error_code ignored;
        fs::remove_all(directory_, ignored);
    }

    fs::path directory_;
};

struct NativeRoot {
    explicit NativeRoot(const Fixture &fixture)
        : engine(sdk::engine::open(PLANB_SEARCH_CAP_FOLDER)), root(open_root(fixture)) {
        CHECK(!root.partial());
    }

    sdk::root open_root(const Fixture &fixture) const {
        const auto path = fixture.path();
        const planb_search_root_options options{PLANB_SEARCH_ROOT_OPTIONS_V1_SIZE,
            PLANB_SEARCH_ROOT_FOLDER, path.data(), path.size(), nullptr, nullptr};
        return sdk::root::open(engine, options);
    }

    sdk::engine engine;
    sdk::root root;
};

using DirectRoot = std::unique_ptr<ffssw_index, decltype(&ffssw_index_release)>;
using DirectQuery = std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)>;

DirectRoot open_direct(const Fixture &fixture) {
    const auto path = fixture.path();
    ffssw_index *index = nullptr;
    uint64_t skipped = 0;
    const auto code = ffssw_open_folder(path.data(), path.size(), nullptr, nullptr, &index, &skipped);
    DirectRoot result(index, ffssw_index_release);
    CHECK(code == FFSSW_OK && skipped == 0 && result);
    return result;
}

struct Filter {
    std::u16string_view text;
    std::u16string_view extension;
    uint32_t sdk_flags;
    uint32_t direct_flags;
    uint32_t direct_mode;
};

sdk::query open_sdk(const sdk::root &root, const Filter &filter) {
    const auto text = units(filter.text);
    const auto extension = units(filter.extension);
    const planb_search_query_options options{PLANB_SEARCH_QUERY_OPTIONS_V1_SIZE, filter.sdk_flags,
        text.data(), text.size(), extension.data(), extension.size()};
    return sdk::query::open(root, options);
}

DirectQuery open_direct(const DirectRoot &root, const Filter &filter) {
    const auto text = units(filter.text);
    const auto extension = units(filter.extension);
    const ffssw_query_term term{text.data(), text.size()};
    const ffssw_query_options options{FFSSW_QUERY_OPTIONS_V1_SIZE, filter.direct_flags,
        filter.direct_mode, 0, &term, 1, FFSSW_QUERY_AND, extension.data(), extension.size()};
    ffssw_query *cursor = nullptr;
    CHECK(ffssw_query_create_ex(root.get(), &options, &cursor) == FFSSW_OK);
    return DirectQuery(cursor, ffssw_query_release);
}

struct Match {
    std::u16string name;
    std::u16string path;
    uint32_t kind;
    bool operator==(const Match &) const = default;
};

std::u16string direct_text(const DirectQuery &query, ffssw_entry_id id,
    decltype(&ffssw_name_copy) copy) {
    size_t size = 0;
    CHECK(copy(query.get(), id, nullptr, 0, &size) == FFSSW_BUFFER_TOO_SMALL);
    std::vector<uint16_t> buffer(size);
    CHECK(copy(query.get(), id, buffer.data(), buffer.size(), &size) == FFSSW_OK);
    return {buffer.begin(), buffer.end() - 1};
}

std::vector<Match> page(const DirectQuery &query, size_t capacity) {
    std::vector<ffssw_entry_id> ids(capacity);
    size_t written = 0;
    CHECK(ffssw_query_next(query.get(), ids.data(), ids.size(), &written) == FFSSW_OK);
    std::vector<Match> matches;
    for (size_t i = 0; i < written; ++i) {
        const auto id = ids[i];
        ffssw_inventory_entry entry{};
        entry.size = FFSSW_INVENTORY_ENTRY_V1_SIZE;
        CHECK(ffssw_inventory_get_entry(query.get(), id, &entry) == FFSSW_OK);
        matches.push_back({direct_text(query, id, ffssw_name_copy),
            direct_text(query, id, ffssw_path_copy), entry.kind});
    }
    return matches;
}

std::vector<Match> page(const sdk::query &query, size_t capacity) {
    std::vector<planb_search_hit> hits(capacity);
    std::vector<Match> matches;
    for (const auto hit : query.next(hits))
        matches.push_back({query.name(hit.id), query.path(hit.id), hit.kind});
    return matches;
}

void compare(const sdk::root &root, const DirectRoot &direct, const Filter &filter, size_t expected) {
    const auto search = open_sdk(root, filter);
    const auto baseline = open_direct(direct, filter);
    size_t count = 0;
    for (;;) {
        const auto hits = page(search, 7);
        CHECK(hits == page(baseline, 7));
        if (hits.empty())
            break;
        count += hits.size();
        CHECK(count <= expected);
    }
    CHECK(count == expected);
}

constexpr Filter all{u"", u"", 0, 0, FFSSW_MATCH_EXACT};
constexpr Filter old_name{u"needle.txt", u"", PLANB_SEARCH_QUERY_WILDCARD,
    FFSSW_QUERY_WILDCARD, FFSSW_MATCH_EXACT};
constexpr Filter replacement{u"replacement.bin", u"", 0, 0, FFSSW_MATCH_EXACT};

void timings(const sdk::root &root, const DirectRoot &direct) {
    std::array<int64_t, 31> sdk_ns{};
    std::array<int64_t, 31> direct_ns{};
    const auto sample = [](auto open, int64_t &elapsed) {
        const auto start = Clock::now();
        const auto query = open();
        const auto first_page = page(query, 32);
        elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
        CHECK(first_page.size() == 32);
    };
    for (size_t i = 0; i < sdk_ns.size(); ++i) {
        // Alternate ordering across samples to avoid consistently warming one side.
        const auto sdk_trial = [&] { sample([&] { return open_sdk(root, all); }, sdk_ns[i]); };
        const auto direct_trial = [&] { sample([&] { return open_direct(direct, all); }, direct_ns[i]); };
        if (i % 2 == 0) {
            sdk_trial();
            direct_trial();
        } else {
            direct_trial();
            sdk_trial();
        }
    }
    std::ranges::sort(sdk_ns);
    std::ranges::sort(direct_ns);
    constexpr size_t middle = sdk_ns.size() / 2;
    std::cout << "first_page samples=" << sdk_ns.size() << " hits=32"
              << " SDK_median_ns=" << sdk_ns[middle] << " ffssw_median_ns=" << direct_ns[middle]
              << " SDK_min_ns=" << sdk_ns.front() << " ffssw_min_ns=" << direct_ns.front() << '\n';
}

void differential(const Fixture &fixture, const NativeRoot &native) {
    const auto direct = open_direct(fixture);
    const auto &root = native.root;
    ffssw_generation generation{};
    CHECK(ffssw_get_generation(direct.get(), &generation) == FFSSW_OK);
    const auto cursor = open_sdk(root, all);
    const auto info = cursor.info();
    CHECK(info.root_id != 0 && info.generation == generation.generation && info.skipped == 0);
    CHECK(info.root_id == open_sdk(root, old_name).info().root_id);
    CHECK(info.root_id != open_sdk(native.open_root(fixture), old_name).info().root_id);
    planb_search_query_info undersized{sizeof(uint32_t), 0, 41, 42, 43};
    CHECK(planb_search_query_get_info(cursor.get(), &undersized).code == PLANB_SEARCH_INVALID_ARGUMENT);
    CHECK(undersized.root_id == 41 && undersized.generation == 42 && undersized.skipped == 43);

    std::array<planb_search_hit, PLANB_SEARCH_PAGE_MAX> hits{};
    size_t count = 19;
    CHECK(planb_search_query_next(cursor.get(), hits.data(), 0, &count, nullptr, nullptr).code ==
        PLANB_SEARCH_INVALID_ARGUMENT && count == 0);
    CHECK(planb_search_query_next(cursor.get(), hits.data(), hits.size() + 1, &count, nullptr, nullptr).code ==
        PLANB_SEARCH_INVALID_ARGUMENT && count == 0);
    CHECK(cursor.next(hits).size() == hits.size());
    size_t required = 0;
    uint16_t sentinel = 123;
    CHECK(planb_search_hit_path(cursor.get(), hits[0].id, &sentinel, 1, &required).code ==
        PLANB_SEARCH_BUFFER_TOO_SMALL && sentinel == 123 && required > 1);
    CHECK(planb_search_hit_name(cursor.get(), 0, nullptr, 0, &required).code ==
        PLANB_SEARCH_INVALID_ARGUMENT && required == 0);

#ifdef _WIN32
    constexpr auto full_path = u"docs\\needle.txt";
    constexpr size_t file_count = 517;
#else
    constexpr auto full_path = u"docs/needle.txt";
    constexpr size_t file_count = 518;
    const char16_t byte_escape[] = {char16_t(0xdcff)};
    compare(root, direct, {std::u16string_view(byte_escape, 1), u"", 0, 0, FFSSW_MATCH_EXACT}, 1);
#endif
    compare(root, direct, all, file_count + 2);
    compare(root, direct, old_name, 2);
    compare(root, direct, {u"NEEDLE.TXT", u"", PLANB_SEARCH_QUERY_IGNORE_CASE, 0, FFSSW_MATCH_IGNORE_CASE}, 3);
    compare(root, direct, {u"", u"bin", PLANB_SEARCH_QUERY_FILES_ONLY, FFSSW_QUERY_FILES_ONLY, FFSSW_MATCH_EXACT}, 513);
    compare(root, direct, {full_path, u"txt", PLANB_SEARCH_QUERY_FULL_PATH, FFSSW_QUERY_FULL_PATH, FFSSW_MATCH_EXACT}, 1);
    compare(root, direct, {u"docs", u"", PLANB_SEARCH_QUERY_DIRECTORIES_ONLY, FFSSW_QUERY_DIRECTORIES_ONLY, FFSSW_MATCH_EXACT}, 1);
    compare(root, direct, {u"R\u00e9sum\u00e9", u"txt", 0, 0, FFSSW_MATCH_EXACT}, 1);
    const Filter regex{u"^needle\\.txt$", u"", PLANB_SEARCH_QUERY_REGEX, FFSSW_QUERY_REGEX, FFSSW_MATCH_EXACT};
    if (PLANB_TEST_EXPECT_REGEX) {
        compare(root, direct, regex, 2);
    } else {
        bool rejected = false;
        try {
            (void)open_sdk(root, regex);
        } catch (const sdk::error &error) {
            rejected = error.result().code == PLANB_SEARCH_UNSUPPORTED;
        }
        CHECK(rejected);
    }
    timings(root, direct);
}

class PageGate {
public:
    static int poll(void *context) {
        auto &gate = *static_cast<PageGate *>(context);
        std::unique_lock lock(gate.mutex_);
        ++gate.entered_;
        gate.changed_.notify_all();
        if (!gate.changed_.wait_for(lock, 5s, [&] { return gate.released_; })) {
            ++gate.timeouts_;
            return 1;
        }
        return 0;
    }

    bool wait_for(size_t count) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, 5s, [&] { return entered_ == count; });
    }

    void release() {
        {
            const std::lock_guard lock(mutex_);
            released_ = true;
        }
        changed_.notify_all();
    }

    size_t timeouts() const noexcept { return timeouts_; } // After reader settlement.

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    size_t entered_ = 0;
    size_t timeouts_ = 0;
    bool released_ = false;
};

struct ReleaseGate {
    PageGate &gate;
    ~ReleaseGate() { gate.release(); }
};

void test_concurrent_readers(const sdk::root &root) {
    const auto left = open_sdk(root, old_name);
    const auto right = open_sdk(root, replacement);
    PageGate gate;
    auto read = [&](const sdk::query &cursor) {
        std::array<planb_search_hit, 4> hits{};
        std::vector<std::u16string> names;
        for (const auto match : cursor.next(hits, PageGate::poll, &gate))
            names.push_back(cursor.name(match.id));
        return names;
    };
    std::future<std::vector<std::u16string>> first, second;
    const ReleaseGate cleanup{gate};
    first = std::async(std::launch::async, read, std::cref(left));
    second = std::async(std::launch::async, read, std::cref(right));
    const bool overlapped = gate.wait_for(2);
    gate.release();
    const auto left_names = first.get();
    const auto right_names = second.get();
    CHECK(overlapped && gate.timeouts() == 0);
    CHECK((left_names == std::vector<std::u16string>{u"needle.txt", u"needle.txt"}));
    CHECK((right_names == std::vector<std::u16string>{u"replacement.bin"}));
    std::cout << "concurrent page polls=2 settled=2 timeouts=0\n";
}

void replace_mid_page(const NativeRoot &native) {
    auto active = open_sdk(native.root, old_name);
    auto old = std::move(active);
    PageGate gate;
    planb_search_hit hit{789, 987};
    size_t written = 123;
    auto reader = std::async(std::launch::async, [&] {
        return planb_search_query_next(old.get(), &hit, 1, &written, PageGate::poll, &gate);
    });
    const ReleaseGate cleanup{gate};
    CHECK(gate.wait_for(1));
    active = open_sdk(native.root, replacement);
    old.cancel();
    CHECK(active.info().root_id == old.info().root_id);
    // The replacement can complete while the old nonempty page is held before delivery.
    const auto fresh_hits = page(active, 1);
    gate.release();
    const auto cancelled = reader.get();
    CHECK(gate.timeouts() == 0 && cancelled.code == PLANB_SEARCH_CANCELLED);
    CHECK(written == 0 && hit.id == 789 && hit.kind == 987);
    CHECK(fresh_hits.size() == 1 && fresh_hits[0].name == u"replacement.bin");
    CHECK(page(active, 1).empty());
    CHECK(planb_search_query_next(old.get(), &hit, 1, &written, nullptr, nullptr).code ==
        PLANB_SEARCH_CANCELLED && written == 0);

    const auto poll_cancelled = open_sdk(native.root, old_name);
    const auto cancel = [](void *) { return 1; };
    CHECK(planb_search_query_next(poll_cancelled.get(), &hit, 1, &written, cancel, nullptr).code ==
        PLANB_SEARCH_CANCELLED && written == 0);
    CHECK(planb_search_query_next(poll_cancelled.get(), &hit, 1, &written, nullptr, nullptr).code ==
        PLANB_SEARCH_CANCELLED && written == 0);
    std::cout << "old nonempty page held=1 replacement completed while held=1 old writes=0 "
                 "settled=1 timeouts=0 permanent cancellation=2\n";
}

} // namespace

int main(int argc, char **argv) {
    try {
        CHECK(argc == 2);
        const std::string_view mode(argv[1]);
        CHECK(mode == "differential" || mode == "concurrency" || mode == "replacement");
        const Fixture fixture(mode);
        const NativeRoot native(fixture);
        if (mode == "differential")
            differential(fixture, native);
        else if (mode == "concurrency")
            test_concurrent_readers(native.root);
        else
            replace_mid_page(native);
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
