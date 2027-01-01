// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <planb/search.h>
#include <planb/search.hpp>
#include <planb/predicates.h>
#include "recoll_response.hpp"
#include "sync_state.hpp"

#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace {

namespace fs = std::filesystem;
using Content = std::unique_ptr<planb_search_content, decltype(&planb_search_content_release)>;
using Report = std::unique_ptr<planb_search_content_report, decltype(&planb_search_content_report_release)>;
using Results = std::unique_ptr<planb_search_content_results, decltype(&planb_search_content_results_release)>;

void require(bool condition, const char *description, planb_search_status result = {}) {
    if (!condition) {
        std::cerr << description << " (status " << result.code << ", domain " << result.domain
                  << ", detail " << result.detail << ")\n";
        std::exit(1);
    }
}

planb_search_status open(const fs::path &bundle, const fs::path &profile, planb_search_content **out) {
    const auto bundle_path = bundle.u16string();
    const auto profile_path = profile.u16string();
    const std::vector<uint16_t> bundle_units(bundle_path.begin(), bundle_path.end());
    const std::vector<uint16_t> profile_units(profile_path.begin(), profile_path.end());
    const planb_search_content_options options{PLANB_SEARCH_CONTENT_OPTIONS_V1_SIZE, 0,
        bundle_units.data(), bundle_units.size(), profile_units.data(), profile_units.size()};
    return planb_search_content_open(&options, out);
}

void filename_available() {
    const planb_search_engine_options input{PLANB_SEARCH_ENGINE_OPTIONS_V1_SIZE,
        PLANB_SEARCH_ABI_VERSION, PLANB_SEARCH_CAP_FOLDER, 0};
    planb_search_engine *engine = nullptr;
    const auto result = planb_search_engine_open(&input, &engine);
    require(result.code == PLANB_SEARCH_OK && engine, "filename engine available", result);
    planb_search_engine_release(engine);
}

void contract() {
    planb_search_content *content = nullptr;
    auto result = planb_search_content_open(nullptr, &content);
    require(result.code == PLANB_SEARCH_INVALID_ARGUMENT && !content, "null options", result);
    planb_search_content_options too_small{};
    too_small.size = sizeof(too_small) - 1;
    result = planb_search_content_open(&too_small, &content);
    require(result.code == PLANB_SEARCH_INVALID_ARGUMENT && !content, "short options", result);
    planb_search_content_report *report = nullptr;
    result = planb_search_content_probe(nullptr, nullptr, &report);
    require(result.code == PLANB_SEARCH_INVALID_ARGUMENT && !report, "null probe options and handle", result);
    size_t bytes = 9;
    require(!planb_search_content_report_json(nullptr, &bytes) && bytes == 0, "null report");
    planb_search_content_report_release(nullptr);
    planb_search_content_release(nullptr);
    result = planb_search_content_index(nullptr, nullptr, 0, nullptr);
    require(result.code == PLANB_SEARCH_INVALID_ARGUMENT, "null index options and handle", result);
    result = planb_search_content_sync(nullptr, nullptr, nullptr, nullptr);
    require(result.code == PLANB_SEARCH_INVALID_ARGUMENT, "null sync options and handle", result);
    planb_search_content_results *hits = nullptr;
    result = planb_search_content_query(nullptr, nullptr, nullptr, &hits);
    require(result.code == PLANB_SEARCH_INVALID_ARGUMENT && !hits, "null query options and handle", result);
    int more = 1;
    require(planb_search_content_results_count(nullptr, &more) == 0 && !more, "null page count");
    planb_search_content_hit hit{};
    hit.size = sizeof(hit);
    result = planb_search_content_results_hit(nullptr, 0, &hit);
    require(result.code == PLANB_SEARCH_INVALID_ARGUMENT, "null page hit", result);
    planb_search_content_results_release(nullptr);
#ifdef _WIN32
    result = open(L"relative bundle", L"relative profile", &content);
    require(result.code == PLANB_SEARCH_INVALID_ARGUMENT && !content, "absolute path required", result);
#else
    result = open("/bundle", "/profile", &content);
    require(result.code == PLANB_SEARCH_UNSUPPORTED && !content, "unsupported target", result);
#endif
    filename_available();
}

void protocol() {
    using namespace planb::content;
    const std::string header = "Recoll query: Query(example)\r\n";
    const std::string first = "url ZmlsZTovLy9DOi9jYWbDqS9hcmNoaXZlLnppcA== "
        "ipath aW5uZXIuemlwOmZpcnN0L2VudHJ5LnR4dA== mtype dGV4dC9wbGFpbg== "
        "title Q2Fmw6k= filename ZW50cnkudHh0 abstract NSA6ICZsdDt0YWc+ICZhbXA7bHQ7IENhZsOpG+KArgo= \r\n";
    const std::string second = "url ZmlsZTovLy9DOi9zYW1lLnR4dA== mtype dGV4dC9wbGFpbg== "
        "abstract LTEgOiBQcmVtacOocmUK \n";
    std::vector<ContentHit> hits;
    require(parse_recoll_output(header + "2 results\r\n" + first + second, 0, 2, hits) && hits.size() == 2,
        "parse tagged CRLF/LF rows with their exact count");
    require(hits[0].url == "file:///C:/caf\xc3\xa9/archive.zip" &&
        hits[0].ipath == "inner.zip:first/entry.txt" && hits[0].mime_type == "text/plain" &&
        hits[0].title == "Caf\xc3\xa9" && hits[0].filename == "entry.txt", "provenance and metadata decoding");
    require(hits[0].location == 5 && hits[0].passage == "<tag> &lt; Caf\xc3\xa9  ",
        "decode plain text once and neutralize controls");
    require(hits[1].location == 0 && hits[1].ipath.empty() && hits[1].passage == "Premi\xc3\xa8re",
        "missing location and member path");
    for (const auto *invalid : {"url ZmlsZTovLy9DOi9zYW1lLnR4dA==\n", "url ? mtype dGV4dC9wbGFpbg==\n",
        "url ZmlsZTovLy9DOi9zYW1lLnR4dA== mtype AB==\n",
        "url aHR0cDovL2V4YW1wbGUudGVzdC8= mtype dGV4dC9wbGFpbg==\n",
        "url ZmlsZTovLy9DOi9zYW1lLnR4dA== mtype dGV4dC9wbGFpbg== mtype dGV4dC9wbGFpbg==\n",
        "url ZmlsZTovLy9DOi9zYW1lLnR4dA== mtype dGV4dC9wbGFpbg== title 7aCA\n"}) {
        hits.clear();
        require(!parse_recoll_output(header + "1 results\n" + invalid, 0, 2, hits), "reject a malformed row");
    }
    hits.clear();
    require(!parse_recoll_output(header + "2 results (printing  1 max):\n" + first + second, 0, 1, hits),
        "reject excess page rows");
    hits.clear();
    require(!parse_recoll_output(header + "1 results\n" + first.substr(0, first.size() - 1), 0, 1, hits),
        "reject truncated row");
    require(parse_recoll_output(header + "0 results\n", 0, 1, hits) && hits.empty(), "valid empty result");
    require(parse_recoll_output(header + "Printing at most -2 results from first 2\n", 2, 2, hits) && hits.empty(),
        "valid page beyond the final row");
    require(parse_recoll_output(header + "Printing at most -1 results from first 1\n" + second, 1, 2, hits) &&
        hits.size() == 1, "valid tail page from a nonzero offset");
    require(literal_terms("\"caf\xc3\xa9\"* OR ^mtype:text$ -x [a?]") == "caf\xc3\xa9 OR mtype text x a",
        "plain search strips phrase, field, wildcard and anchor punctuation");
    require(valid_utf8("\xf0\x9f\x8c\x9f") && !valid_utf8("\xf4\x90\x80\x80") &&
        !valid_utf8("\xe0\x80\x80") && !valid_utf8(std::string_view("a\0b", 3)), "strict UTF-8 input");
}

void sync_state() {
    using namespace planb::content;
    require(eligible_source(u"a\\caf\u00e9.TXT") && eligible_source(u"x.zip") &&
        !eligible_source(u"a\\.hidden\\x.txt") && !eligible_source(u".hidden.txt") &&
        !eligible_source(u"a.txt:stream") && !eligible_source(u"..\\escape.txt") &&
        !eligible_source(u"a \\x.txt") && !eligible_source(u"x.exe"),
        "shared admission rejects exclusions, traversal, special path syntax and unsupported types");
    SyncState state;
    state.root = u"C:\\documents";
    state.root_identity = {123, 456, 789};
    state.processed_generation = 2;
    state.index_commits = 4;
    state.coverage = PLANB_SEARCH_CONTENT_COVERAGE_PARTIAL;
    state.journal = {10, 20, 33};
    const SourceVersion version{{7, 8, 9}, 10, 11, 12};
    const std::array<unsigned char, 32> fingerprint{13, 14, 15};
    state.sources.emplace(u"a\\caf\u00e9.TXT", IndexedSource{version, fingerprint, SourceState::indexed, 0});
    state.sources.emplace(u"alias.txt", IndexedSource{version, fingerprint, SourceState::pending, 2});
    state.sources.emplace(u"removed.txt", IndexedSource{version, {}, SourceState::tombstone, 0});
    std::ostringstream bytes(std::ios::binary);
    require(write_sync_state(bytes, state), "write profile generation and index state");
    std::istringstream input(bytes.str(), std::ios::binary);
    const auto parsed = read_sync_state(input);
    require(parsed && parsed->root == state.root && parsed->root_identity == state.root_identity &&
        parsed->processed_generation == 2 && parsed->index_commits == 4 && parsed->sources.size() == 3 &&
        parsed->coverage == PLANB_SEARCH_CONTENT_COVERAGE_PARTIAL && parsed->journal.next == 33 &&
        parsed->sources.at(u"a\\caf\u00e9.TXT").version == version &&
        parsed->sources.at(u"a\\caf\u00e9.TXT").fingerprint == fingerprint &&
        parsed->sources.at(u"a\\caf\u00e9.TXT").state == SourceState::indexed &&
        parsed->sources.at(u"alias.txt").state == SourceState::pending &&
        parsed->sources.at(u"alias.txt").attempts == 2 &&
        parsed->sources.at(u"removed.txt").state == SourceState::tombstone,
        "preserve raw path, coverage, journal, fingerprints, retries and tombstones");
    std::istringstream short_read(bytes.str().substr(0, bytes.str().size() - 1), std::ios::binary);
    require(!read_sync_state(short_read), "reject incomplete durable state");
    require(!journal_discontinuity({10, 20, 33}, {10, 20, 34}) &&
        journal_discontinuity({10, 20, 33}, {10, 21, 33}) &&
        journal_discontinuity({10, 20, 33}, {11, 20, 33}) &&
        journal_discontinuity({10, 20, 33}, {10, 20, 32}) &&
        journal_discontinuity({10, 20, 33}, {}),
        "classify journal identity reset, volume replacement, cursor rollback and disappearance");
}

#ifdef _WIN32
Content open_profile(const fs::path &bundle, const fs::path &profile) {
    planb_search_content *raw = nullptr;
    const auto result = open(bundle, profile, &raw);
    require(result.code == PLANB_SEARCH_OK && raw, "open private profile", result);
    return {raw, planb_search_content_release};
}

void probe_profile(const Content &content, const fs::path &report_path) {
    const planb_search_content_run run{PLANB_SEARCH_CONTENT_RUN_V1_SIZE, 60000, nullptr, nullptr};
    planb_search_content_report *raw = nullptr;
    const auto result = planb_search_content_probe(content.get(), &run, &raw);
    const Report report(raw, planb_search_content_report_release);
    require(result.code == PLANB_SEARCH_OK && report, "run capabilities with isolated PATH", result);
    size_t bytes = 0;
    const char *json = planb_search_content_report_json(report.get(), &bytes);
    std::ofstream file(report_path, std::ios::binary);
    require(json && bytes > 0 && file.write(json, bytes), "save capability JSON");
}

void native(const fs::path &root) {
    const auto bundle = root / L"relocated bundle";
    const auto profile1 = root / L"profiles" / L"first profile";
    const auto profile2 = root / L"profiles" / L"second profile";
    const std::string path_before = std::getenv("PATH");
    auto first = open_profile(bundle, profile1);
    const auto second = open_profile(bundle, profile2);
    planb_search_content *raw = nullptr;
    auto result = open(bundle, profile1, &raw);
    require(result.code == PLANB_SEARCH_BUSY && !raw, "same profile is locked", result);
    require(fs::is_regular_file(profile1 / L"recoll.conf") && fs::is_regular_file(profile2 / L"recoll.conf"),
        "separate configurations");

    unsigned polls = 0;
    planb_search_content_run run{PLANB_SEARCH_CONTENT_RUN_V1_SIZE, 60000, [](void *count) -> int {
        return ++*static_cast<unsigned *>(count) == 2;
    }, &polls};
    planb_search_content_report *report = nullptr;
    result = planb_search_content_probe(first.get(), &run, &report);
    require(result.code == PLANB_SEARCH_CANCELLED && !report && polls == 2, "cancel a started probe", result);
    run = {PLANB_SEARCH_CONTENT_RUN_V1_SIZE, 1, nullptr, nullptr};
    result = planb_search_content_probe(first.get(), &run, &report);
    require(result.code == PLANB_SEARCH_TIMED_OUT && !report, "whole child timeout", result);

    probe_profile(first, root / L"first report.json");
    probe_profile(second, root / L"second report.json");
    first.reset();
    first = open_profile(bundle, profile1);

    result = open(root / L"missing bundle", root / L"unused profile", &raw);
    require(result.code == PLANB_SEARCH_UNSUPPORTED && result.domain == PLANB_SEARCH_DOMAIN_RECOLL &&
        result.detail == PLANB_SEARCH_RECOLL_PACKAGE_MISSING && !raw && !fs::exists(root / L"unused profile"),
        "missing package preserves filename capability", result);
    const auto manifest = bundle / L"runtime-inputs.json";
    {
        std::ofstream corrupt(manifest, std::ios::binary | std::ios::app);
        require(static_cast<bool>(corrupt << ' '), "corrupt the disposable manifest");
    }
    result = open(bundle, root / L"corrupt profile", &raw);
    require(result.code == PLANB_SEARCH_IO_ERROR && result.domain == PLANB_SEARCH_DOMAIN_RECOLL &&
        result.detail == PLANB_SEARCH_RECOLL_PACKAGE_INVALID && !raw && !fs::exists(root / L"corrupt profile"),
        "reject corrupt manifest before provisioning", result);
    run.timeout_ms = 60000;
    result = planb_search_content_probe(first.get(), &run, &report);
    require(result.code == PLANB_SEARCH_IO_ERROR && result.detail == PLANB_SEARCH_RECOLL_PACKAGE_INVALID && !report,
        "reject manifest changed after open", result);
    require(path_before == std::getenv("PATH"), "parent PATH unchanged");
    filename_available();
}

const planb_search_content_run retrieval_run{PLANB_SEARCH_CONTENT_RUN_V1_SIZE, 30000, nullptr, nullptr};

void index(const Content &content, const std::vector<fs::path> &paths) {
    std::vector<std::vector<uint16_t>> storage;
    storage.reserve(paths.size());
    for (const auto &path : paths) {
        const auto text = path.u16string();
        storage.emplace_back(text.begin(), text.end());
    }
    std::vector<planb_search_content_file> files;
    files.reserve(paths.size());
    for (const auto &path : storage)
        files.push_back({path.data(), path.size()});
    const auto result = planb_search_content_index(content.get(), files.data(), files.size(), &retrieval_run);
    require(result.code == PLANB_SEARCH_OK, "index selected files with real Recoll", result);
}

Results query(const Content &content, std::string_view text, uint32_t mode = PLANB_SEARCH_CONTENT_LITERAL,
              uint32_t offset = 0, uint32_t limit = PLANB_SEARCH_CONTENT_PAGE_MAX, uint32_t location = 0) {
    const planb_search_content_query_options options{PLANB_SEARCH_CONTENT_QUERY_OPTIONS_V1_SIZE, mode,
        text.data(), text.size(), offset, limit, location, 0};
    planb_search_content_results *raw = nullptr;
    const auto result = planb_search_content_query(content.get(), &options, &retrieval_run, &raw);
    require(result.code == PLANB_SEARCH_OK && raw, "query real Recoll", result);
    return {raw, planb_search_content_results_release};
}

std::string_view text(planb_search_utf8_view value) {
    require(value.data && value.data[value.bytes] == '\0', "borrowed hit field is NUL-terminated");
    return {value.data, value.bytes};
}

planb_search_content_hit result_hit(const Results &page, size_t index) {
    planb_search_content_hit hit{};
    hit.size = sizeof(hit);
    const auto result = planb_search_content_results_hit(page.get(), index, &hit);
    require(result.code == PLANB_SEARCH_OK, "read typed hit", result);
    return hit;
}

void write_row(std::ostream &file, std::string_view label, const planb_search_content_hit &hit) {
    file << label << '\t' << text(hit.url) << '\t' << text(hit.ipath) << '\t' << text(hit.mime_type)
         << '\t' << text(hit.title) << '\t' << text(hit.filename) << '\t' << hit.location << '\n';
    require(static_cast<bool>(file), "write typed fields for direct comparison");
}

void hybrid_retrieval(const fs::path &docs, const Content &content) {
    using namespace planb::search;
    const auto owner = engine::open(PLANB_SEARCH_CAP_HYBRID);
    const auto pin = [&](const fs::path &path) {
        const auto spelling = path.u16string();
        const std::vector<uint16_t> encoded(spelling.begin(), spelling.end());
        const planb_search_root_options options{PLANB_SEARCH_ROOT_OPTIONS_V1_SIZE,
            PLANB_SEARCH_ROOT_FOLDER, encoded.data(), encoded.size(), nullptr, nullptr};
        return root::open(owner, options);
    };
    const auto child = pin(docs / L"one");
    const auto parent = pin(docs);
    const planb_search_hybrid_source sources[]{{parent.get(), content.get()}, {child.get(), nullptr}};
    const auto start = [&](uint64_t id, std::u16string_view name, std::string_view terms) {
        const std::vector<uint16_t> encoded(name.begin(), name.end());
        const planb_search_query_options filename{PLANB_SEARCH_QUERY_OPTIONS_V1_SIZE,
            PLANB_SEARCH_QUERY_FILES_ONLY, encoded.data(), encoded.size(), nullptr, 0};
        const planb_search_content_query_options retrieval{PLANB_SEARCH_CONTENT_QUERY_OPTIONS_V1_SIZE,
            PLANB_SEARCH_CONTENT_LITERAL, terms.data(), terms.size(), 0, 0, 0, 0};
        const planb_search_hybrid_options options{PLANB_SEARCH_HYBRID_OPTIONS_V1_SIZE,
            32, 1, retrieval_run.timeout_ms, id, sources, std::size(sources), &filename, &retrieval};
        return hybrid_query::open(options);
    };

    auto physical = start(501, u"same.txt", "cardinalquartz");
    std::set<uint64_t> rows;
    std::set<uint64_t> combined;
    std::set<std::string> urls;
    bool final = false;
    for (auto event = physical.next(10000); event; event = physical.next(10000)) {
        const auto row = event.info();
        require(row.query_id == 501 && row.type != PLANB_SEARCH_HYBRID_ERROR,
            "native hybrid physical event", row.status);
        if (row.type == PLANB_SEARCH_HYBRID_INSERT)
            rows.insert(row.anchor);
        if (row.type == PLANB_SEARCH_HYBRID_INSERT || row.type == PLANB_SEARCH_HYBRID_ENRICH) {
            if (row.sources == (PLANB_SEARCH_HYBRID_FILENAME | PLANB_SEARCH_HYBRID_CONTENT)) {
                require(row.exact_filename && text(row.content.ipath).empty() &&
                    text(row.content.passage).find("cardinalquartz") != std::string_view::npos,
                    "native hybrid fuses names and plain body hits");
                combined.insert(row.anchor);
                urls.emplace(text(row.content.url));
            }
        } else if (row.type == PLANB_SEARCH_HYBRID_FINAL) {
            final = row.filename_health.state == PLANB_SEARCH_HYBRID_COMPLETE &&
                row.content_health.state == PLANB_SEARCH_HYBRID_COMPLETE;
        }
    }
    require(final && rows.size() == 2 && combined == rows && urls.size() == 2,
        "native root overlap and Recoll keep exactly two physical files with distinct URLs");

    auto nested = start(502, u"outer.zip", "zipmarmalade");
    rows.clear();
    uint64_t member_anchor = 0;
    for (auto event = nested.next(10000); event; event = nested.next(10000)) {
        const auto row = event.info();
        require(row.query_id == 502 && row.type != PLANB_SEARCH_HYBRID_ERROR,
            "native hybrid nested event", row.status);
        if (row.type != PLANB_SEARCH_HYBRID_INSERT)
            continue;
        rows.insert(row.anchor);
        if (row.sources == PLANB_SEARCH_HYBRID_CONTENT) {
            require(text(row.content.url).ends_with("/outer.zip") &&
                text(row.content.ipath).find("inner.zip") != std::string_view::npos &&
                text(row.content.ipath).find("first/entry.txt") != std::string_view::npos,
                "native hybrid retains full nested URL and member path");
            member_anchor = row.anchor;
        }
    }
    require(rows.size() == 2 && rows.contains(member_anchor),
        "native hybrid separates nested member from its physical archive");
}

void typed_pagination(const fs::path &docs, const Content &content) {
    fs::create_directory(docs / L"eligible");
    fs::create_directory(docs / L"budget-decoys");
    const auto target = docs / L"eligible" / L"last.txt";
    {
        std::ofstream file(target, std::ios::binary);
        file << "budgetfinder ";
        for (size_t i = 0; i < 250; ++i)
            file << "an unrelated sentence explains the ordinary maintenance of the kitchen ";
    }
    std::vector<fs::path> inputs{target};
    for (size_t i = 0; i < 260; ++i) {
        const auto candidate = docs / L"budget-decoys" / (L"outside" + std::to_wstring(i) + L".txt");
        std::ofstream file(candidate, std::ios::binary);
        file << "occlusionbudget " << i;
        if (i < 60)
            file << " budgetfinder";
        inputs.push_back(candidate);
        if (inputs.size() == 64) {
            file.close();
            index(content, inputs);
            inputs.clear();
        }
    }
    if (!inputs.empty())
        index(content, inputs);
    const auto first = query(content, "budgetfinder", PLANB_SEARCH_CONTENT_LITERAL, 0, 24);
    require(planb_search_content_results_count(first.get(), nullptr) == 24, "first lexical page is full");
    for (size_t i = 0; i < 24; ++i)
        require(text(result_hit(first, i).url).find("/budget-decoys/") != std::string_view::npos,
            "first lexical page contains only decoys");
    const auto overflow = query(content, "occlusionbudget", PLANB_SEARCH_CONTENT_LITERAL, 255, 4);
    require(planb_search_content_results_count(overflow.get(), nullptr) >= 2,
        "decoy-only query exceeds the typed raw page ceiling");

    const auto owner = planb::search::engine::open(PLANB_SEARCH_CAP_HYBRID);
    const auto spelling = docs.u16string();
    const std::vector<uint16_t> encoded(spelling.begin(), spelling.end());
    const planb_search_root_options root_options{PLANB_SEARCH_ROOT_OPTIONS_V1_SIZE,
        PLANB_SEARCH_ROOT_FOLDER, encoded.data(), encoded.size(), nullptr, nullptr};
    const auto selected = planb::search::root::open(owner, root_options);
    const planb_search_predicate under{{"under", 5}, {"eligible", 8}};
    const planb_search_predicate_options criteria_options{sizeof(criteria_options), PLANB_SEARCH_PREDICATE_LITERAL,
        PLANB_SEARCH_DATE_ISO, 0, &under, 1, {}};
    planb_search_predicates *raw_criteria = nullptr;
    require(planb_search_predicates_prepare(&criteria_options, &raw_criteria).code == PLANB_SEARCH_OK,
        "prepare subtree predicate");
    const std::unique_ptr<planb_search_predicates, decltype(&planb_search_predicates_release)>
        criteria(raw_criteria, planb_search_predicates_release);
    const auto scan = [&](std::string_view term, size_t expected, uint32_t state) {
        const uint16_t unrelated[] = {'n', 'o', '-', 'n', 'a', 'm', 'e'};
        const planb_search_query_options filename{PLANB_SEARCH_QUERY_OPTIONS_V1_SIZE,
            PLANB_SEARCH_QUERY_FILES_ONLY, unrelated, std::size(unrelated), nullptr, 0};
        const planb_search_content_query_options retrieval{PLANB_SEARCH_CONTENT_QUERY_OPTIONS_V1_SIZE,
            PLANB_SEARCH_CONTENT_LITERAL, term.data(), term.size(), 0, 0, 0, 0};
        const planb_search_hybrid_source source{selected.get(), content.get()};
        const planb_search_hybrid_options options{PLANB_SEARCH_HYBRID_OPTIONS_V1_SIZE,
            24, 4, retrieval_run.timeout_ms, 503, &source, 1, &filename, &retrieval};
        planb_search_hybrid_query *raw = nullptr;
        require(planb_search_hybrid_open_predicates(&options, criteria.get(), nullptr, &raw).code == PLANB_SEARCH_OK,
            "open bounded typed lexical scan");
        const std::unique_ptr<planb_search_hybrid_query, decltype(&planb_search_hybrid_release)>
            stream(raw, planb_search_hybrid_release);
        size_t rows = 0;
        for (;;) {
            planb_search_hybrid_event *raw_event = nullptr;
            require(planb_search_hybrid_next(stream.get(), 30000, &raw_event).code == PLANB_SEARCH_OK && raw_event,
                "read typed lexical page event");
            const std::unique_ptr<planb_search_hybrid_event, decltype(&planb_search_hybrid_event_release)>
                event(raw_event, planb_search_hybrid_event_release);
            planb_search_hybrid_event_info info{PLANB_SEARCH_HYBRID_EVENT_INFO_V1_SIZE};
            require(planb_search_hybrid_event_get(event.get(), &info).code == PLANB_SEARCH_OK,
                "inspect typed lexical page event");
            require(info.type != PLANB_SEARCH_HYBRID_ERROR, "typed lexical query completes on the native adapter",
                info.status);
            if (info.type == PLANB_SEARCH_HYBRID_INSERT) {
                require(info.sources == PLANB_SEARCH_HYBRID_CONTENT &&
                    text(info.content.url).ends_with("/eligible/last.txt"), "only the eligible late row is returned");
                ++rows;
            }
            if (info.type == PLANB_SEARCH_HYBRID_FINAL) {
                require(rows == expected && info.content_health.state == state,
                    "typed count and bounded scan health match");
                break;
            }
        }
    };
    scan("budgetfinder", 1, PLANB_SEARCH_HYBRID_COMPLETE);
    scan("occlusionbudget", 0, PLANB_SEARCH_HYBRID_LIMITED);
    std::cout << "typed Recoll reached the late eligible row and reported bounded exhaustion\n";
}

void retrieval(const fs::path &root) {
    const auto bundle = root / L"relocated bundle";
    const auto docs = root / L"documents";
    auto content = open_profile(bundle, root / L"retrieval profile");
    const auto isolated = open_profile(bundle, root / L"independent profile");
    index(content, {docs / L"one/same.txt", docs / L"two/same.txt", docs / L"caf\u00e9.txt",
        docs / L"metadata.html", docs / L"text.pdf", docs / L"three pages.pdf", docs / L"outer.zip"});
    index(isolated, {docs / L"unselected.txt"});

    std::ofstream rows(root / L"sdk rows.tsv", std::ios::binary);
    std::set<std::string> duplicate_urls;
    for (uint32_t offset = 0; offset < 2; ++offset) {
        const auto page = query(content, "cardinalquartz", PLANB_SEARCH_CONTENT_LITERAL, offset, 1);
        int more = 0;
        require(planb_search_content_results_count(page.get(), &more) == 1 && more == (offset == 0),
            "duplicate basenames page independently");
        const auto hit = result_hit(page, 0);
        require(text(hit.ipath).empty() && text(hit.mime_type) == "text/plain" &&
            text(hit.url).ends_with("/same.txt") && text(hit.passage).find("cardinalquartz") != std::string_view::npos,
            "plain hit carries URL, MIME and matched passage");
        duplicate_urls.emplace(text(hit.url));
        write_row(rows, "duplicates", hit);
    }
    require(duplicate_urls.size() == 2, "duplicate basenames have distinct URLs");
    require(planb_search_content_results_count(query(content, "cardinalquartz", PLANB_SEARCH_CONTENT_LITERAL,
        2, 1).get(), nullptr) == 0, "page beyond last hit");
    require(planb_search_content_results_count(query(content, "unselectedmarigold").get(), nullptr) == 0 &&
        planb_search_content_results_count(query(isolated, "unselectedmarigold").get(), nullptr) == 1,
        "untouched files and independently indexed profile stay isolated");

    const auto single = [&](std::string_view label, std::string_view term, uint32_t mode = PLANB_SEARCH_CONTENT_LITERAL,
                            uint32_t location = 0) {
        auto page = query(content, term, mode, 0, PLANB_SEARCH_CONTENT_PAGE_MAX, location);
        require(planb_search_content_results_count(page.get(), nullptr) == 1, "exactly one matching member");
        write_row(rows, label, result_hit(page, 0));
        return page;
    };
    const auto unicode = single("unicode", "caf\xc3\xa9raindrop");
    require(text(result_hit(unicode, 0).url).ends_with("/caf\xc3\xa9.txt"), "lossless UTF-8 URL");
    const auto literal = query(content, "\"lark quokka\"");
    require(planb_search_content_results_count(literal.get(), nullptr) == 2, "literal quotes are punctuation");
    for (size_t i = 0; i < 2; ++i)
        write_row(rows, "literal-quotes", result_hit(literal, i));
    single("raw-quotes", "\"lark quokka\"", PLANB_SEARCH_CONTENT_RECOLL_SYNTAX);
    require(planb_search_content_results_count(query(content, "title:titlecitrine").get(), nullptr) == 0,
        "literal title prefix cannot invoke field syntax");
    const auto metadata = single("metadata", "title:titlecitrine", PLANB_SEARCH_CONTENT_RECOLL_SYNTAX);
    require(text(result_hit(metadata, 0).title) == "titlecitrine", "typed title metadata");

    const auto attachment = single("attachment", "pdfattachocelot");
    const auto member = result_hit(attachment, 0);
    require(text(member.url).ends_with("/text.pdf") && text(member.ipath) == "pdf-member.txt" &&
        text(member.mime_type) == "text/plain", "attachment-only query keeps member identity and MIME");
    const auto pdf = single("pdf-body", "pdfbodylantern");
    const auto pdf_hit = result_hit(pdf, 0);
    require(text(pdf_hit.ipath).empty() && text(pdf_hit.mime_type) == "application/pdf" &&
        pdf_hit.location_kind == PLANB_SEARCH_CONTENT_LOCATION_UNKNOWN && pdf_hit.location == 0 &&
        text(pdf_hit.passage).find("pdfbodylantern") != std::string_view::npos, "one-page PDF passage with unknown location");
    const auto multipage = single("pdf-page", "multipagecinnabar");
    const auto located = result_hit(multipage, 0);
    require(text(located.ipath).empty() && text(located.mime_type) == "application/pdf" &&
        located.location_kind == PLANB_SEARCH_CONTENT_LOCATION_PAGE && located.location > 0 &&
        text(located.passage).find("multipagecinnabar") != std::string_view::npos, "multi-page PDF has a Recoll page location");
    const auto line = single("pdf-line", "multipagecinnabar", PLANB_SEARCH_CONTENT_LITERAL,
        PLANB_SEARCH_CONTENT_LOCATION_LINE);
    const auto line_hit = result_hit(line, 0);
    require(line_hit.location_kind == PLANB_SEARCH_CONTENT_LOCATION_LINE && line_hit.location > 0 &&
        text(line_hit.passage).find("multipagecinnabar") != std::string_view::npos, "PDF has a Recoll line location");
    const auto nested = single("nested", "zipmarmalade");
    const auto nested_hit = result_hit(nested, 0);
    require(text(nested_hit.url).ends_with("/outer.zip") && text(nested_hit.ipath).find("inner.zip") != std::string_view::npos &&
        text(nested_hit.ipath).find("first/entry.txt") != std::string_view::npos && text(nested_hit.mime_type) == "text/plain",
        "nested ZIP keeps the full member path");

    hybrid_retrieval(docs, content);
    typed_pagination(docs, content);
    content.reset();
    require(text(result_hit(attachment, 0).ipath) == "pdf-member.txt", "results outlive the content profile");
}

planb_search_content_sync_info sync(const Content &content, const fs::path &root,
    planb_search_code expected = PLANB_SEARCH_OK, uint32_t flags = 0,
    planb_search_content_sync_progress_fn progress = nullptr, void *context = nullptr) {
    const auto name = root.u16string();
    const std::vector<uint16_t> units(name.begin(), name.end());
    const planb_search_content_sync_options options{PLANB_SEARCH_CONTENT_SYNC_OPTIONS_V2_SIZE, flags,
        units.data(), units.size(), progress, context};
    planb_search_content_sync_info info{PLANB_SEARCH_CONTENT_SYNC_INFO_V2_SIZE};
    const auto result = planb_search_content_sync(content.get(), &options, &retrieval_run, &info);
    require(result.code == expected, "synchronize ffssw inventory with real Recoll", result);
    return info;
}

void write_document(const fs::path &path, std::string_view contents) {
    std::ofstream file(path, std::ios::binary);
    require(static_cast<bool>(file << contents), "write synthetic source");
}

std::set<std::string> urls(const Content &content, std::string_view term) {
    const auto page = query(content, term);
    std::set<std::string> values;
    for (size_t i = 0; i < planb_search_content_results_count(page.get(), nullptr); ++i)
        values.emplace(text(result_hit(page, i).url));
    return values;
}

void incremental(const fs::path &fixture) {
    const auto bundle = fixture / L"relocated bundle";
    const auto profile = fixture / L"incremental profile";
    const auto root = fixture / L"selected documents";
    fs::create_directories(root / L".excluded");
    const auto original = root / L"first.txt";
    const auto alias = root / L"alias.TXT";
    const auto moving = root / L"caf\u00e9.txt";
    const auto renamed = root / L"moved.txt";
    const auto deleted = root / L"deleted.txt";
    write_document(original, "syncumber aliasoriginal");
    fs::create_hard_link(original, alias);
    write_document(moving, "syncumber movingoriginal");
    write_document(deleted, "syncumber deletionoriginal");
    write_document(root / L".excluded" / L"private.txt", "excludedcontent");
    write_document(root / L"unsupported.bin", "excludedcontent");
    const auto initial_bytes = 2 * fs::file_size(original) + fs::file_size(moving) + fs::file_size(deleted);

    auto content = open_profile(bundle, profile);
    auto info = sync(content, root);
    require(info.coverage == PLANB_SEARCH_CONTENT_COVERAGE_COMPLETE && info.processed_generation == 1 &&
        info.index_commits == 1 && info.inspected == 4 && info.submitted == 4 && info.failed == 0 &&
        info.files_read == 4 && info.bytes_read == initial_bytes,
        "first generation counts actual fingerprint reads and one extraction submission per occurrence");
    require(urls(content, "syncumber").size() == 4 && urls(content, "aliasoriginal").size() == 2 &&
        urls(content, "excludedcontent").empty(), "read complete inventory with distinct hard-link URLs");

    content.reset();
    content = open_profile(bundle, profile);
    info = sync(content, root);
    require(info.processed_generation == 2 && info.index_commits == 1 && info.submitted == 0 &&
        info.inspected == 4 && info.removed == 0 && info.files_read == 0 && info.bytes_read == 0,
        "unchanged reopened profile only checks metadata without source reads or Recoll work");

    const auto locked = CreateFileW(moving.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    require(locked != INVALID_HANDLE_VALUE, "acquire exclusive handle for inaccessible-hit fixture");
    require(urls(content, "movingoriginal").empty(), "readability enforced during query");
    CloseHandle(locked);

    write_document(original, "syncumber aliasupdated");
    fs::rename(moving, renamed);
    fs::remove(deleted);
    require(urls(content, "deletionoriginal").empty() && urls(content, "movingoriginal").empty() &&
        urls(content, "aliasoriginal").empty(), "deleted, moved and changed inputs are suppressed before sync");
    info = sync(content, root);
    require(info.processed_generation == 3 && info.index_commits == 3 && info.submitted == 3 &&
        info.removed == 2 && info.failed == 0 && info.files_read == 3 &&
        info.bytes_read == 2 * fs::file_size(original) + fs::file_size(renamed),
        "batch targeted writes and old-URL purges with exact reads");

    const auto clean = open_profile(bundle, fixture / L"clean reference");
    index(clean, {original, alias, renamed});
    for (const auto *term : {"syncumber", "aliasupdated", "movingoriginal", "aliasoriginal", "deletionoriginal"})
        require(urls(content, term) == urls(clean, term), "incremental query equals independent clean index");
    require(urls(content, "syncumber").size() == 3 && urls(content, "aliasupdated").size() == 2,
        "updated hard-link aliases and surviving moved source remain searchable");
    const auto path = original.u16string();
    const std::vector<uint16_t> units(path.begin(), path.end());
    const planb_search_content_file direct{units.data(), units.size()};
    auto result = planb_search_content_index(content.get(), &direct, 1, &retrieval_run);
    require(result.code == PLANB_SEARCH_INVALID_ARGUMENT, "managed profiles reject direct writes", result);

    fs::remove(renamed);
    require(urls(content, "movingoriginal").empty(), "newly deleted source normally suppressed");
    content.reset();
    const auto state = profile / L"planb-index-state.bin";
    const auto saved = fixture / L"saved managed state.bin";
    fs::rename(state, saved);
    content = open_profile(bundle, profile);
    const std::string_view stale = "movingoriginal";
    const planb_search_content_query_options options{PLANB_SEARCH_CONTENT_QUERY_OPTIONS_V1_SIZE,
        PLANB_SEARCH_CONTENT_LITERAL, stale.data(), stale.size(), 0, 20, 0, 0};
    for (const bool corrupt : {false, true}) {
        if (corrupt)
            write_document(state, "corrupt state");
        planb_search_content_results *hits = nullptr;
        result = planb_search_content_query(content.get(), &options, &retrieval_run, &hits);
        require(result.code == PLANB_SEARCH_IO_ERROR && !hits,
            "missing or corrupt state must never expose an unfiltered stale Recoll hit after reopen", result);
        result = planb_search_content_index(content.get(), &direct, 1, &retrieval_run);
        require(result.code == PLANB_SEARCH_IO_ERROR, "missing or corrupt managed state must block direct writes", result);
    }
    content.reset();
    fs::remove(state);
    fs::rename(saved, state);
    std::cout << "sync: source files/bytes initial 4/" << initial_bytes << ", unchanged 0/0, updated 3/"
              << info.bytes_read << ", removed 2 occurrences\n";
}

planb::content::SyncState read_profile_state(const fs::path &profile) {
    std::ifstream input(profile / L"planb-index-state.bin", std::ios::binary);
    auto state = planb::content::read_sync_state(input);
    require(state.has_value(), "read the fixture's durable managed state");
    return std::move(*state);
}

void write_fixture_state(const fs::path &profile, const planb::content::SyncState &state) {
    std::ofstream file(profile / L"planb-index-state.bin", std::ios::binary | std::ios::trunc);
    require(planb::content::write_sync_state(file, state), "write controlled managed-state fixture");
    file.close();
    require(static_cast<bool>(file), "close controlled managed-state fixture");
}

void recovery_process(const fs::path &bundle, const fs::path &fixture, std::wstring_view action,
                      bool erase, uint32_t phase) {
    using planb::content::SourceState;
    const auto root = fixture / L"documents";
    const auto profile = fixture / L"profile";
    const auto original = root / L"tracked.txt";
    const auto stable = root / L"stable.txt";
    fs::create_directories(root);
    auto content = open_profile(bundle, profile);
    if (action == L"seed") {
        write_document(original, "oldbeetroot");
        write_document(stable, "stablecobalt");
        require(sync(content, root).processed_generation == 1, "publish the interruption baseline");
        if (erase)
            fs::remove(original);
        else
            write_document(original, "newbeetroot");
        return;
    }
    if (action == L"die") {
        const auto kill = [](uint32_t current, void *target) {
            if (current == *static_cast<const uint32_t *>(target)) {
                TerminateProcess(GetCurrentProcess(), 86);
                std::abort();
            }
        };
        sync(content, root, PLANB_SEARCH_OK, 0, kill, &phase);
        require(false, "worker should have died at its requested commit boundary");
    }

    const auto interrupted = read_profile_state(profile);
    const auto tracked = interrupted.sources.at(u"tracked.txt").state;
    const bool settled_batch = phase >= PLANB_SEARCH_CONTENT_SYNC_AFTER_BATCH;
    require(interrupted.processed_generation ==
            (phase == PLANB_SEARCH_CONTENT_SYNC_AFTER_GENERATION ? 2 : 1) &&
        tracked == (settled_batch ? (erase ? SourceState::tombstone : SourceState::indexed) :
            (erase ? SourceState::pending_removal : SourceState::pending)),
        "interrupted batch and generation retain independent durable outcomes");
    require(urls(content, "oldbeetroot").empty() &&
        urls(content, "newbeetroot").size() == (!erase && settled_batch ? 1u : 0u),
        "only committed current content is visible after worker death");
    const auto repaired = sync(content, root);
    require(repaired.processed_generation ==
            (phase == PLANB_SEARCH_CONTENT_SYNC_AFTER_GENERATION ? 3 : 2) &&
        repaired.submitted == (!erase && !settled_batch ? 1u : 0u) &&
        repaired.removed == (erase && !settled_batch ? 1u : 0u) && repaired.failed == 0,
        "replay handles uncertain provider commits without repeating acknowledged work");
    const auto reference = open_profile(bundle, fixture / L"reference");
    index(reference, erase ? std::vector<fs::path>{stable} : std::vector<fs::path>{stable, original});
    for (const auto *term : {"oldbeetroot", "newbeetroot", "stablecobalt"})
        require(urls(content, term) == urls(reference, term), "recovered provider agrees with clean reference");
}

void recovery_coverage(const fs::path &bundle, const fs::path &fixture, std::wstring_view action) {
    using planb::content::SourceState;
    const auto root = fixture / L"documents";
    const auto profile = fixture / L"profile";
    const auto gone = root / L"gone.txt";
    const auto stable = root / L"stable.txt";
    fs::create_directories(root);
    const auto content = open_profile(bundle, profile);
    if (action == L"seed") {
        write_document(gone, "missingalder");
        write_document(stable, "perennialpine");
        require(sync(content, root).processed_generation == 1, "publish coverage baseline");
        const auto offline = fixture / L"temporarily-offline";
        fs::rename(root, offline);
        const auto info = sync(content, root, PLANB_SEARCH_PARTIAL);
        const auto state = read_profile_state(profile);
        require(info.coverage == PLANB_SEARCH_CONTENT_COVERAGE_OFFLINE && info.removed == 0 &&
            info.processed_generation == 1 && state.coverage == PLANB_SEARCH_CONTENT_COVERAGE_OFFLINE &&
            state.sources.size() == 2 && urls(content, "perennialpine").empty(), "offline retains covered records");
        fs::rename(offline, root);
        fs::remove(gone);
    } else if (action == L"partial") {
        const auto info = sync(content, root, PLANB_SEARCH_PARTIAL);
        const auto state = read_profile_state(profile);
        require(info.coverage == PLANB_SEARCH_CONTENT_COVERAGE_PARTIAL && info.removed == 0 &&
            info.processed_generation == 1 && state.coverage == PLANB_SEARCH_CONTENT_COVERAGE_PARTIAL &&
            state.sources.at(u"gone.txt").state == SourceState::indexed &&
            urls(content, "missingalder").empty(), "partial ffssw inventory cannot prove a delete");
    } else {
        const auto info = sync(content, root);
        require(info.coverage == PLANB_SEARCH_CONTENT_COVERAGE_COMPLETE && info.removed == 1 &&
            info.processed_generation == 2 && read_profile_state(profile).sources.at(u"gone.txt").state ==
            SourceState::tombstone, "restored full coverage confirms deletion and retains a tombstone");
        const auto maintenance = sync(content, root, PLANB_SEARCH_OK, PLANB_SEARCH_CONTENT_SYNC_MAINTENANCE);
        require((maintenance.recovery_flags & PLANB_SEARCH_CONTENT_SYNC_RECONCILED) &&
            maintenance.files_read == 1 && maintenance.submitted == 0 && maintenance.removed == 0 &&
            read_profile_state(profile).sources.size() == 1, "maintenance validates content and compacts old tombstones");
        require(urls(content, "perennialpine").size() == 1 && urls(content, "missingalder").empty(),
            "confirmed deletion retains the covered results");
    }
}

void recovery_retry(const fs::path &bundle, const fs::path &fixture) {
    using namespace planb::content;
    const auto root = fixture / L"documents";
    const auto profile = fixture / L"profile";
    fs::create_directories(root);
    const auto content = open_profile(bundle, profile);
    write_document(root / L"retry.txt", "retrylavender");
    const auto diagnostics = profile / L"planb-index-diagnostics.txt";
    const auto lock = CreateFileW(diagnostics.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
    require(lock != INVALID_HANDLE_VALUE, "lock the provider diagnostics destination");
    for (uint8_t attempt = 1; attempt <= sync_attempt_limit; ++attempt) {
        const auto info = sync(content, root, PLANB_SEARCH_PARTIAL);
        const auto state = read_profile_state(profile);
        require(info.submitted == 1 && info.failed == 1 && info.processed_generation == 0 &&
            state.sources.at(u"retry.txt").attempts == attempt, "persist one failed attempt per sync");
    }
    CloseHandle(lock);
    auto info = sync(content, root, PLANB_SEARCH_PARTIAL);
    require(info.submitted == 0 && info.files_read == 0 && info.failed == 1,
        "exhausted unchanged source does not loop or reextract");
    info = sync(content, root, PLANB_SEARCH_OK, PLANB_SEARCH_CONTENT_SYNC_MAINTENANCE);
    require(info.submitted == 1 && info.failed == 0 && info.processed_generation == 1 &&
        urls(content, "retrylavender").size() == 1, "maintenance retries a repaired source");
}

void recovery_content(const fs::path &bundle, const fs::path &fixture) {
    const auto root = fixture / L"documents";
    const auto profile = fixture / L"profile";
    const auto missed = root / L"missed.txt";
    const auto replaced = root / L"replaced.txt";
    fs::create_directories(root);
    const auto content = open_profile(bundle, profile);
    write_document(missed, "missedorchid");
    write_document(replaced, "formerwalnut");
    require(sync(content, root).processed_generation == 1, "publish fingerprint baseline");
    const auto mtime = fs::last_write_time(missed);
    write_document(missed, "mendedorchid");
    fs::last_write_time(missed, mtime);
    require(fs::file_size(missed) == 12 && fs::last_write_time(missed) == mtime,
        "simulate equal size and restored modification time");

    // Simulate a lost journal write with identical version metadata in the
    // consumer. Preserve the old fingerprint and real Recoll content.
    const auto handle = CreateFileW(missed.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, 0, nullptr);
    FILE_BASIC_INFO basic{};
    require(handle != INVALID_HANDLE_VALUE &&
        GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic)), "read current source timestamps");
    CloseHandle(handle);
    auto state = read_profile_state(profile);
    state.sources.at(u"missed.txt").version.changed = basic.ChangeTime.QuadPart;
    state.sources.at(u"missed.txt").version.written = basic.LastWriteTime.QuadPart;
    state.journal = {10, 20, 33};
    write_fixture_state(profile, state);
    const auto replacement = fixture / L"replacement.tmp";
    write_document(replacement, "latestwalnut");
    const auto replaced_time = fs::last_write_time(replaced);
    fs::last_write_time(replacement, replaced_time);
    fs::rename(replacement, replaced);
    require(fs::file_size(replaced) == 12 && fs::last_write_time(replaced) == replaced_time,
        "replace with new source identity, same length and timestamps");
    const auto info = sync(content, root);
    require((info.recovery_flags & PLANB_SEARCH_CONTENT_SYNC_JOURNAL_GAP) &&
        (info.recovery_flags & PLANB_SEARCH_CONTENT_SYNC_RECONCILED) && info.coverage ==
        PLANB_SEARCH_CONTENT_COVERAGE_COMPLETE && info.files_read == 2 && info.submitted == 2 &&
        info.processed_generation == 2 && read_profile_state(profile).journal.id == 0,
        "journal discontinuity validates missed content and an equal-size replacement");
    const auto reference = open_profile(bundle, fixture / L"reference");
    index(reference, {missed, replaced});
    for (const auto *term : {"missedorchid", "mendedorchid", "formerwalnut", "latestwalnut"})
        require(urls(content, term) == urls(reference, term), "reconciled results equal independent clean reference");
    require(urls(content, "mendedorchid").size() == 1 && urls(content, "latestwalnut").size() == 1,
        "validated contents are searchable");

    state = read_profile_state(profile);
    state.processed_generation = 31;
    write_fixture_state(profile, state);
    const auto scheduled = sync(content, root);
    require(scheduled.processed_generation == 32 &&
        (scheduled.recovery_flags & PLANB_SEARCH_CONTENT_SYNC_RECONCILED) &&
        scheduled.files_read == 2 && scheduled.bytes_read == 24 && scheduled.submitted == 0 &&
        scheduled.index_commits == state.index_commits,
        "generation 32 reads both unchanged fingerprints without extracting either source");
    const auto ordinary = sync(content, root);
    require(ordinary.processed_generation == 33 &&
        !(ordinary.recovery_flags & PLANB_SEARCH_CONTENT_SYNC_RECONCILED) &&
        ordinary.files_read == 0 && ordinary.bytes_read == 0 && ordinary.submitted == 0 &&
        ordinary.index_commits == state.index_commits,
        "the next unchanged generation skips both fingerprint reads and extraction");
    std::cout << "recovery: unchanged generation 32 read 2/24 and submitted 0, generation 33 read 0/0 and submitted 0\n";
}
#endif

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t **argv) {
    if (argc == 7 && std::wstring_view(argv[1]) == L"recovery-process") {
        recovery_process(argv[2], argv[3], argv[4], std::wstring_view(argv[5]) == L"remove",
            static_cast<uint32_t>(std::wcstoul(argv[6], nullptr, 10)));
        return 0;
    }
    if (argc == 5 && std::wstring_view(argv[1]) == L"recovery-coverage") {
        recovery_coverage(argv[2], argv[3], argv[4]);
        return 0;
    }
    if (argc == 4 && std::wstring_view(argv[1]) == L"recovery-retry") {
        recovery_retry(argv[2], argv[3]);
        return 0;
    }
    if (argc == 4 && std::wstring_view(argv[1]) == L"recovery-content") {
        recovery_content(argv[2], argv[3]);
        return 0;
    }
    if (argc == 3 && std::wstring_view(argv[1]) == L"sync") {
        incremental(fs::path(argv[2]));
        return 0;
    }
    if (argc == 3 && std::wstring_view(argv[1]) == L"retrieval") {
        retrieval(fs::path(argv[2]));
        return 0;
    }
    if (argc == 2 && std::wstring_view(argv[1]) == L"protocol") {
        protocol();
        return 0;
    }
    if (argc == 2 && std::wstring_view(argv[1]) == L"sync-state") {
        sync_state();
        return 0;
    }
    if (argc == 2) {
        native(fs::path(argv[1]));
        return 0;
    }
    contract();
}
#else
int main(int argc, char **argv) {
    if (argc == 2 && std::string_view(argv[1]) == "protocol") {
        protocol();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "sync-state") {
        sync_state();
        return 0;
    }
    contract();
}
#endif
