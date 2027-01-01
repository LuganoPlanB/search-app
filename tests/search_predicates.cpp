// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <planb/predicates.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)

namespace {
namespace fs = std::filesystem;
using namespace std::chrono;
template <typename T, auto release>
using Owned = std::unique_ptr<T, decltype(release)>;
using Criteria = Owned<planb_search_predicates, planb_search_predicates_release>;
using Stream = Owned<planb_search_hybrid_query, planb_search_hybrid_release>;
using Units = std::vector<uint16_t>;

planb_search_utf8_view view(std::string_view text) { return {text.data(), text.size()}; }

Criteria prepare(std::initializer_list<planb_search_predicate> fields, uint32_t origin = PLANB_SEARCH_PREDICATE_LITERAL,
    uint32_t date_order = PLANB_SEARCH_DATE_ISO, std::string_view literal = {}) {
    const planb_search_predicate_options options{sizeof(options), origin, date_order, 0,
        fields.begin(), fields.size(), view(literal)};
    planb_search_predicates *raw = nullptr;
    CHECK(planb_search_predicates_prepare(&options, &raw).code == PLANB_SEARCH_OK && raw);
    return Criteria(raw, planb_search_predicates_release);
}

planb_search_predicate condition(std::string_view field, std::string_view value) {
    return {view(field), view(value)};
}

planb_search_predicate_preview preview(const Criteria &prepared) {
    planb_search_predicate_preview value{sizeof(value)};
    CHECK(planb_search_predicates_preview(prepared.get(), &value).code == PLANB_SEARCH_OK);
    return value;
}

Units units(std::u16string_view text) { return {text.begin(), text.end()}; }

struct Workspace {
    fs::path directory;
    fs::path selected;
    Workspace() {
        directory = fs::temp_directory_path() /
            ("planb-predicate-" + std::to_string(steady_clock::now().time_since_epoch().count()));
        CHECK(fs::create_directory(directory));
        selected = directory / "selected";
        CHECK(fs::create_directory(selected));
        CHECK(fs::create_directory(selected / "allowed"));
        CHECK(fs::create_directory(selected / "elsewhere"));
    }
    ~Workspace() {
        std::error_code ignored;
        fs::remove_all(directory, ignored);
    }
};

void add(const fs::path &path, const year_month_day &date) {
    std::ofstream(path, std::ios::binary) << "fixture";
    const auto when = sys_days(date) + hours(8);
    const auto offset = duration_cast<fs::file_time_type::duration>(when - system_clock::now());
    // Both clock samples represent the same wall time. Place the fixture
    // well inside its UTC day so their subsecond difference is immaterial.
    fs::last_write_time(path, fs::file_time_type::clock::now() + offset);
}

Stream query(planb_search_root *root, const Criteria &criteria, std::u16string_view term = u"",
    std::u16string_view extension = u"", uint32_t flags = 0,
    planb_search_code code = PLANB_SEARCH_OK, const planb_search_hybrid_ai_options *ai = nullptr) {
    const auto name = units(term);
    const auto ext = units(extension);
    const planb_search_query_options names{PLANB_SEARCH_QUERY_OPTIONS_V1_SIZE, flags,
        name.data(), name.size(), ext.data(), ext.size()};
    const planb_search_hybrid_source source{root, nullptr};
    const planb_search_hybrid_options options{PLANB_SEARCH_HYBRID_OPTIONS_V1_SIZE, 24, 4, 0, 7,
        &source, 1, &names, nullptr};
    planb_search_hybrid_query *raw = nullptr;
    CHECK(planb_search_hybrid_open_predicates(&options, criteria.get(), ai, &raw).code == code);
    CHECK(bool(raw) == (code == PLANB_SEARCH_OK));
    return Stream(raw, planb_search_hybrid_release);
}

std::vector<std::u16string> paths(const Stream &stream) {
    std::vector<std::u16string> result;
    for (size_t n = 0; n < 128; ++n) {
        planb_search_hybrid_event *raw = nullptr;
        CHECK(planb_search_hybrid_next(stream.get(), 5000, &raw).code == PLANB_SEARCH_OK && raw);
        const Owned<planb_search_hybrid_event, planb_search_hybrid_event_release> event(raw,
            planb_search_hybrid_event_release);
        planb_search_hybrid_event_info info{PLANB_SEARCH_HYBRID_EVENT_INFO_V1_SIZE};
        CHECK(planb_search_hybrid_event_get(event.get(), &info).code == PLANB_SEARCH_OK);
        if (info.type == PLANB_SEARCH_HYBRID_INSERT)
            result.emplace_back(info.path, info.path + info.path_units);
        if (info.type == PLANB_SEARCH_HYBRID_FINAL)
            return result;
    }
    CHECK(false);
    return result;
}

void tests() {
    const Workspace workspace;
    for (unsigned i = 0; i < 60; ++i) {
        add(workspace.selected / ("outside" + std::to_string(i) + ".txt"), 2024y / February / 29);
        add(workspace.selected / "allowed" / ("older" + std::to_string(i) + ".txt"), 2024y / January / 1);
    }
    add(workspace.selected / "allowed/report.txt", 2024y / February / 29);
    add(workspace.selected / "allowed/late.txt", 2024y / March / 1);
    add(workspace.selected / "allowed/report.pdf", 2024y / February / 29);
    add(workspace.selected / "elsewhere/report.txt", 2024y / February / 29);
    add(workspace.selected / "allowed/revoked.txt", 2024y / February / 29);

    planb_search_engine *engine_raw = nullptr;
    const planb_search_engine_options engine_options{PLANB_SEARCH_ENGINE_OPTIONS_V1_SIZE, PLANB_SEARCH_ABI_VERSION, 0, 0};
    CHECK(planb_search_engine_open(&engine_options, &engine_raw).code == PLANB_SEARCH_OK);
    const Owned<planb_search_engine, planb_search_engine_release> engine(engine_raw, planb_search_engine_release);
    planb_search_root *root_raw = nullptr;
    const auto path = units(workspace.selected.u16string());
    const planb_search_root_options root_options{PLANB_SEARCH_ROOT_OPTIONS_V1_SIZE, PLANB_SEARCH_ROOT_FOLDER,
        path.data(), path.size(), nullptr, nullptr};
    CHECK(planb_search_root_open(engine.get(), &root_options, &root_raw).code == PLANB_SEARCH_OK);
    const Owned<planb_search_root, planb_search_root_release> root(root_raw, planb_search_root_release);

    CHECK(fs::remove(workspace.selected / "allowed/revoked.txt"));
    const auto a = condition("extension", "txt");
    const auto b = condition("kind", "file");
    const auto c = condition("under", "allowed");
    const auto d = condition("modified_from", "29/02/2024");
    const auto e = condition("modified_through", "2024-02-29");
    const auto f = condition("modified_from", "02/29/2024");
    const auto literal = prepare({a, b, c, d, e}, PLANB_SEARCH_PREDICATE_LITERAL, PLANB_SEARCH_DATE_DMY);
    const auto proposed = prepare({a, b, c, f, e}, PLANB_SEARCH_PREDICATE_PROPOSED, PLANB_SEARCH_DATE_MDY);
    const auto expect = workspace.selected / "allowed/report.txt";
    for (const auto *criteria : {&literal, &proposed}) {
        const auto info = preview(*criteria);
        CHECK(info.disposition == PLANB_SEARCH_PREDICATE_READY && !info.reason);
        CHECK((std::string_view(info.interpreted.data, info.interpreted.bytes) ==
            "extension=txt\nkind=file\nunder=allowed\nmodified_from=2024-02-29\nmodified_through=2024-02-29\n"));
        const auto hits = paths(query(root.get(), *criteria));
        CHECK(hits.size() == 1 && workspace.selected / fs::path(hits.front()) == expect);
    }
    const auto folders = prepare({condition("kind", "directory"), c});
    const auto found = paths(query(root.get(), folders));
    CHECK(found.size() == 1 && found.front() == u"allowed");

    const auto blocked = [&](const Criteria &criteria, uint32_t cause, uint32_t index) {
        const auto info = preview(criteria);
        CHECK(info.disposition == PLANB_SEARCH_PREDICATE_BLOCKED && !info.interpreted.bytes);
        CHECK(info.reason == cause && info.condition_index == index);
        static_cast<void>(query(root.get(), criteria, {}, {}, 0, PLANB_SEARCH_INVALID_ARGUMENT));
    };
    blocked(prepare({a, condition("owner", "other")}), PLANB_SEARCH_PREDICATE_UNKNOWN, 1);
    blocked(prepare({a, condition("under", "")}, PLANB_SEARCH_PREDICATE_PROPOSED),
        PLANB_SEARCH_PREDICATE_MISSING, 1);
    blocked(prepare({a, condition("extension", "pdf")}), PLANB_SEARCH_PREDICATE_CONFLICT, 1);
    blocked(prepare({a, condition("kind", "directory")}), PLANB_SEARCH_PREDICATE_CONFLICT, 1);
    blocked(prepare({e, condition("modified_from", "2024-03-01")}), PLANB_SEARCH_PREDICATE_CONFLICT, 1);
    blocked(prepare({condition("under", "allowed/../")}), PLANB_SEARCH_PREDICATE_INVALID, 0);
    blocked(prepare({condition("modified_through", "29/02/2023")}, PLANB_SEARCH_PREDICATE_LITERAL,
        PLANB_SEARCH_DATE_DMY), PLANB_SEARCH_PREDICATE_INVALID, 0);
    blocked(prepare({condition("modified_from", "01/02/2024")}), PLANB_SEARCH_PREDICATE_INVALID, 0);
    blocked(prepare({}, PLANB_SEARCH_PREDICATE_PROPOSED), PLANB_SEARCH_PREDICATE_MISSING, UINT32_MAX);
    static_cast<void>(query(root.get(), literal, {}, u"pdf", 0, PLANB_SEARCH_INVALID_ARGUMENT));
    static_cast<void>(query(root.get(), literal, {}, {}, PLANB_SEARCH_QUERY_DIRECTORIES_ONLY, PLANB_SEARCH_INVALID_ARGUMENT));
    static_cast<void>(query(root.get(), literal, {}, {}, UINT32_C(0x80000000), PLANB_SEARCH_INVALID_ARGUMENT));

    const auto fallback = prepare({}, PLANB_SEARCH_PREDICATE_PROPOSED, PLANB_SEARCH_DATE_ISO, "report");
    const auto info = preview(fallback);
    CHECK(info.disposition == PLANB_SEARCH_PREDICATE_LITERAL_FALLBACK && info.reason == PLANB_SEARCH_PREDICATE_MISSING);
    const planb_search_hybrid_ai_options unavailable{sizeof(unavailable), 12, nullptr, nullptr, nullptr, view("report")};
    CHECK(paths(query(root.get(), fallback, u"report", u"pdf", PLANB_SEARCH_QUERY_FILES_ONLY,
        PLANB_SEARCH_OK, &unavailable)).size() == 1);
    static_cast<void>(query(root.get(), fallback, {}, u"pdf", 0, PLANB_SEARCH_INVALID_ARGUMENT));
    static_cast<void>(query(root.get(), fallback, u"report", u"pdf", PLANB_SEARCH_QUERY_WILDCARD,
        PLANB_SEARCH_INVALID_ARGUMENT));
    static_cast<void>(query(root.get(), fallback, u"report", u"pdf", UINT32_C(0x80000000),
        PLANB_SEARCH_INVALID_ARGUMENT));

    // Preserve the file identity through a hard link, but replace its root.
    // The pinned query must reject the new directory's native identity.
    const auto moved = workspace.directory / "retired";
    fs::rename(workspace.selected, moved);
    CHECK(fs::create_directories(workspace.selected / "allowed"));
    fs::create_hard_link(moved / "allowed/report.txt", expect);
    CHECK(paths(query(root.get(), literal)).empty());
    std::cout << "predicate preview, localized UTC dates, intersections, fallback and stale permissions passed\n";
}

} // namespace

int main() {
    try {
        tests();
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
