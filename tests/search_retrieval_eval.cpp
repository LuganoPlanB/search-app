// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <planb/predicates.h>

#ifdef PLANB_SEARCH_EVALUATE_UNQUALIFIED_AI
#include "hybrid_sources.hpp"
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <numeric>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#endif

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)

namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using Units = std::vector<uint16_t>;
template <typename T, auto release>
using Owned = std::unique_ptr<T, decltype(release)>;

void check(planb_search_status result) {
    if (result.code)
        throw std::runtime_error("SDK " + std::to_string(result.code) + "/" +
            std::to_string(result.domain) + "/" + std::to_string(result.detail));
}

std::string utf8(const fs::path &path) {
    const auto value = path.u8string();
    return {value.begin(), value.end()};
}

Units units(const fs::path &path) {
    const auto value = path.u16string();
    return {value.begin(), value.end()};
}

Units units(std::string_view text) { return units(fs::path(std::u8string(text.begin(), text.end()))); }
planb_search_utf8_view view(std::string_view text) { return {text.data(), text.size()}; }

double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

int64_t measurement_ticks() {
#ifdef _WIN32
    LARGE_INTEGER tick{};
    CHECK(QueryPerformanceCounter(&tick));
    return tick.QuadPart;
#else
    return 0;
#endif
}

uint64_t peak_bytes() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS values{sizeof(values)};
    CHECK(GetProcessMemoryInfo(GetCurrentProcess(), &values, sizeof(values)));
    return values.PeakWorkingSetSize;
#else
    struct rusage values{};
    CHECK(getrusage(RUSAGE_SELF, &values) == 0);
    return static_cast<uint64_t>(values.ru_maxrss) * 1024;
#endif
}

#ifdef _WIN32
uint64_t peak_commit_bytes() {
    PROCESS_MEMORY_COUNTERS values{sizeof(values)};
    CHECK(GetProcessMemoryInfo(GetCurrentProcess(), &values, sizeof(values)));
    return values.PeakPagefileUsage;
}
#endif

struct Workspace {
    fs::path root;
    Workspace() {
        root = fs::temp_directory_path() / ("planb-eval-" + std::to_string(Clock::now().time_since_epoch().count()));
        CHECK(fs::create_directory(root));
        CHECK(fs::create_directory(root / "docs"));
    }
    ~Workspace() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
};

struct Record {
    std::string name;
    std::string document;
    std::string path;
};

struct Query {
    std::string id;
    std::string text;
    std::map<std::string, unsigned> grades;
};

std::vector<Record> documents(const fs::path &fixtures, const fs::path &root, const std::string &version) {
    std::ifstream input(fixtures / ("retrieval-" + version + "-documents.tsv"));
    std::vector<Record> result;
    std::string line;
    while (std::getline(input, line)) {
        const auto first = line.find('\t');
        CHECK(first != std::string::npos);
        const auto name = line.substr(0, first);
        const auto file = root / name;
        const auto body = line.substr(first + 1);
        std::ofstream(file, std::ios::binary) << body;
        result.push_back({name, body, utf8(file)});
    }
    CHECK(result.size() == 30);
    return result;
}

std::vector<Query> judgments(const fs::path &fixtures, const std::string &version) {
    std::ifstream input(fixtures / ("retrieval-" + version + "-judgments.tsv"));
    std::vector<Query> result;
    std::string line;
    while (std::getline(input, line)) {
        const auto first = line.find('\t');
        const auto second = line.find('\t', first + 1);
        CHECK(first != std::string::npos && second != std::string::npos);
        Query query{line.substr(0, first), line.substr(first + 1, second - first - 1), {}};
        size_t pos = second + 1;
        while (pos < line.size()) {
            const auto colon = line.find(':', pos);
            const auto end = line.find(',', colon);
            CHECK(colon != std::string::npos && colon + 1 < line.size());
            query.grades.emplace(line.substr(pos, colon - pos), std::stoul(line.substr(colon + 1, end - colon - 1)));
            if (end == std::string::npos)
                break;
            pos = end + 1;
        }
        result.push_back(std::move(query));
    }
    CHECK(result.size() == 11);
    return result;
}

struct Run {
    std::vector<std::string> order;
    std::set<std::string> observed_first;
    double first = -1;
    double page = -1;
    double stable = 0;
    double exact = -1;
    planb_search_hybrid_health content_health{};
    planb_search_hybrid_ai_event_info health{};
};

planb_search_query_options name_options(const Units &term, const Units &extension) {
    return {PLANB_SEARCH_QUERY_OPTIONS_V1_SIZE, PLANB_SEARCH_QUERY_IGNORE_CASE | PLANB_SEARCH_QUERY_FILES_ONLY,
        term.data(), term.size(), extension.data(), extension.size()};
}

Run ffssw(planb_search_root *root, const Query &query) {
    const auto term = units(std::string_view(query.text));
    const auto options = name_options(term, {});
    const auto start = Clock::now();
    planb_search_query *raw = nullptr;
    check(planb_search_query_open(root, &options, &raw));
    const Owned<planb_search_query, planb_search_query_release> cursor(raw, planb_search_query_release);
    Run run;
    std::array<planb_search_hit, 24> page{};
    size_t written = 0;
    check(planb_search_query_next(cursor.get(), page.data(), page.size(), &written, nullptr, nullptr));
    if (written)
        run.first = elapsed(start);
    for (size_t i = 0; i < written; ++i) {
        size_t required = 0;
        CHECK(planb_search_hit_name(cursor.get(), page[i].id, nullptr, 0, &required).code == PLANB_SEARCH_BUFFER_TOO_SMALL);
        Units name(required);
        check(planb_search_hit_name(cursor.get(), page[i].id, name.data(), name.size(), &required));
        run.order.emplace_back(name.begin(), name.end() - 1);
        if (run.exact < 0 && run.order.back() == query.text)
            run.exact = elapsed(start);
    }
    run.stable = elapsed(start);
    run.page = run.order.empty() ? -1 : run.stable;
    return run;
}

std::vector<std::string> ascii_words(std::string_view text) {
    std::vector<std::string> result;
    std::string word;
    for (char c : text) {
        const char lower = c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
        if ((lower >= 'a' && lower <= 'z') || (lower >= '0' && lower <= '9'))
            word.push_back(lower);
        else if (!word.empty())
            result.push_back(std::exchange(word, {}));
    }
    if (!word.empty())
        result.push_back(std::move(word));
    return result;
}

Run lexical(planb_search_content *content, const Query &query, const std::vector<Record> &records) {
    const auto start = Clock::now();
    Run run;
    if (content) {
        planb_search_content_results *raw = nullptr;
        const planb_search_content_run timing{PLANB_SEARCH_CONTENT_RUN_V1_SIZE, 5000, nullptr, nullptr};
        const planb_search_content_query_options options{PLANB_SEARCH_CONTENT_QUERY_OPTIONS_V1_SIZE,
            PLANB_SEARCH_CONTENT_LITERAL, query.text.data(), query.text.size(), 0, 24, 0, 0};
        check(planb_search_content_query(content, &options, &timing, &raw));
        const Owned<planb_search_content_results, planb_search_content_results_release>
            results(raw, planb_search_content_results_release);
        for (size_t i = 0; i < planb_search_content_results_count(results.get(), nullptr); ++i) {
            planb_search_content_hit result{PLANB_SEARCH_CONTENT_HIT_V1_SIZE};
            check(planb_search_content_results_hit(results.get(), i, &result));
            const std::string_view url(result.url.data, result.url.bytes);
            run.order.emplace_back(url.substr(url.find_last_of('/') + 1));
        }
    } else {
        const auto query_words = ascii_words(query.text);
        for (const auto &record : records) {
            const auto words = ascii_words(record.document);
            if (std::ranges::all_of(query_words, [&](const auto &word) {
                    return std::ranges::find(words, word) != words.end();
                }))
                run.order.push_back(record.name);
        }
    }
    if (!run.order.empty())
        run.first = elapsed(start);
    run.stable = elapsed(start);
    run.page = run.order.empty() ? -1 : run.stable;
    return run;
}

Run progressive(planb_search_root *root, planb_search_content *content, const Query &query,
    const planb_search_hybrid_ai_options *ai, const Units &extension = {}, bool stop = false, bool joint = false,
    const planb_search_predicates *predicates = nullptr, uint32_t mode = PLANB_SEARCH_CONTENT_LITERAL,
    uint32_t extra_flags = 0, planb_search_code expected_open = PLANB_SEARCH_OK) {
    const auto term = units(std::string_view(query.text));
    auto names = name_options(term, extension);
    names.flags |= extra_flags;
    const planb_search_content_query_options text{PLANB_SEARCH_CONTENT_QUERY_OPTIONS_V1_SIZE,
        mode, query.text.data(), query.text.size(), 0, 0, 0, 0};
    const planb_search_hybrid_source source{root, content};
    const planb_search_hybrid_options options{PLANB_SEARCH_HYBRID_OPTIONS_V1_SIZE,
        PLANB_SEARCH_HYBRID_JOINT_SOURCE_LIMIT, 4,
        content ? 5000U : 0U, 1, &source, 1, &names, content ? &text : nullptr};
    planb_search_hybrid_query *raw = nullptr;
    const auto start = Clock::now();
    const auto opened = predicates ? planb_search_hybrid_open_predicates(&options, predicates, ai, &raw) :
        joint ? planb_search_hybrid_open_joint(&options, ai, &raw) : planb_search_hybrid_open_ai(&options, ai, &raw);
    if (expected_open != PLANB_SEARCH_OK) {
        CHECK(opened.code == expected_open && !raw);
        return {};
    }
    check(opened);
    const Owned<planb_search_hybrid_query, planb_search_hybrid_release> cursor(raw, planb_search_hybrid_release);
    if (stop) {
        planb_search_hybrid_cancel(cursor.get());
        planb_search_hybrid_event *cancelled = nullptr;
        CHECK(planb_search_hybrid_next(cursor.get(), 5000, &cancelled).code == PLANB_SEARCH_CANCELLED && !cancelled);
        return {};
    }
    struct Row {
        uint64_t anchor;
        std::string name;
    };
    std::vector<Row> current;
    Run run;
    for (;;) {
        CHECK(elapsed(start) < 12000);
        planb_search_hybrid_event *raw_event = nullptr;
        check(planb_search_hybrid_next(cursor.get(), 5000, &raw_event));
        CHECK(raw_event);
        const Owned<planb_search_hybrid_event, planb_search_hybrid_event_release> event(raw_event, planb_search_hybrid_event_release);
        planb_search_hybrid_event_info info{PLANB_SEARCH_HYBRID_EVENT_INFO_V1_SIZE};
        check(planb_search_hybrid_event_get(event.get(), &info));
        if (joint && (info.type == PLANB_SEARCH_HYBRID_INSERT || info.type == PLANB_SEARCH_HYBRID_ENRICH) &&
            (info.sources & PLANB_SEARCH_HYBRID_SEMANTIC)) {
            planb_search_hybrid_ai_event_info scored{sizeof(scored)};
            check(planb_search_hybrid_event_get_ai(event.get(), &scored));
            CHECK(scored.semantic.size && scored.rerank_health.state == PLANB_SEARCH_HYBRID_COMPLETE &&
                scored.rerank_health.candidates > 0 &&
                scored.rerank_health.candidates <= PLANB_SEARCH_HYBRID_JOINT_PAIRS);
        }
        if (info.type == PLANB_SEARCH_HYBRID_FINAL) {
            run.stable = elapsed(start);
            if (run.page < 0 && !current.empty())
                run.page = run.stable;
            run.content_health = info.content_health;
            run.health.size = sizeof(run.health);
            check(planb_search_hybrid_event_get_ai(event.get(), &run.health));
            break;
        }
        if (info.type == PLANB_SEARCH_HYBRID_INSERT) {
            CHECK(info.position <= current.size());
            CHECK(info.basename && info.basename_units);
            const std::string name(info.basename, info.basename + info.basename_units);
            current.insert(current.begin() + info.position, {info.anchor, name});
            if (run.first < 0)
                run.first = elapsed(start);
            if (current.size() == 10)
                run.page = elapsed(start);
        } else if (info.type == PLANB_SEARCH_HYBRID_REORDER) {
            CHECK(info.position < current.size() && info.previous_position < current.size());
            CHECK(current[info.previous_position].anchor == info.anchor);
            auto row = std::move(current[info.previous_position]);
            current.erase(current.begin() + info.previous_position);
            current.insert(current.begin() + info.position, std::move(row));
        }
        if (run.exact < 0 && info.exact_filename &&
            (info.type == PLANB_SEARCH_HYBRID_INSERT || info.type == PLANB_SEARCH_HYBRID_ENRICH))
            run.exact = elapsed(start);
        if (!current.empty())
            run.observed_first.insert(current.front().name);
    }
    for (const auto &row : current)
        run.order.push_back(row.name);
    CHECK(std::set(run.order.begin(), run.order.end()).size() == run.order.size());
    return run;
}

struct Metrics {
    std::vector<double> first;
    std::vector<double> pages;
    std::vector<double> stable;
    std::vector<double> exact;
    double recall = 0;
    double ndcg = 0;

    void add(const Query &query, const Run &run) {
        if (run.first >= 0)
            first.push_back(run.first);
        if (run.page >= 0)
            pages.push_back(run.page);
        if (run.exact >= 0)
            exact.push_back(run.exact);
        stable.push_back(run.stable);
        double found = 0, dcg = 0;
        for (size_t i = 0; i < std::min<size_t>(20, run.order.size()); ++i) {
            const auto grade = query.grades.find(run.order[i]);
            if (grade == query.grades.end())
                continue;
            ++found;
            if (i < 10)
                dcg += (std::exp2(grade->second) - 1) / std::log2(i + 2.0);
        }
        std::vector<unsigned> grades;
        for (const auto &entry : query.grades)
            grades.push_back(entry.second);
        std::ranges::sort(grades, std::greater<>());
        double ideal = 0;
        for (size_t i = 0; i < std::min<size_t>(10, grades.size()); ++i)
            ideal += (std::exp2(grades[i]) - 1) / std::log2(i + 2.0);
        recall += found / grades.size();
        ndcg += dcg / ideal;
    }

    static double p95(std::vector<double> values) {
        if (values.empty())
            return -1;
        std::ranges::sort(values);
        return values[(values.size() * 95 + 99) / 100 - 1];
    }

    void print(const char *label) const {
        const auto n = static_cast<double>(stable.size());
        std::cout << label << " recall@20=" << recall / n << " nDCG@10=" << ndcg / n
            << " first_p95_ms=" << p95(first) << " first_n=" << first.size()
            << " first_page_p95_ms=" << p95(pages) << " first_page_n=" << pages.size()
            << " stable_p95_ms=" << p95(stable) << " stable_n=" << stable.size()
            << " first_exact_p95_ms=" << p95(exact) << " first_exact_n=" << exact.size() << '\n';
    }
};

#ifdef PLANB_SEARCH_EVALUATE_UNQUALIFIED_AI
void failing_scorer(planb_search_root *root, const planb_search_semantic *semantic, const Query &query,
    planb_search_status failure) {
    using namespace planb::hybrid;
    RootSnapshot root_state{};
    check(retain_root(*root, root_state));
    const std::vector<SourceRoot> roots{{std::move(root_state), nullptr}};
    const auto term = units(std::string_view(query.text));
    const FilenameOptions filename{PLANB_SEARCH_QUERY_FILES_ONLY, term, {}};
    Progressive stream(3, 4, std::u16string(term.begin(), term.end()), filename.flags);
    stream.start([&](Progressive::Writer &writer) {
        run_filename(roots, filename, 24, writer);
    }, {}, [&](Progressive::Writer &writer) {
        run_semantic(roots, filename, semantic, query.text, PLANB_SEARCH_HYBRID_JOINT_PAIRS,
            nullptr, writer, [&](const auto &passages, auto &, Progressive::Writer &) {
                CHECK(passages.size() == PLANB_SEARCH_HYBRID_JOINT_PAIRS);
                return failure;
            });
    });
    unsigned rows = 0;
    bool reported = false;
    for (;;) {
        std::unique_ptr<planb_search_hybrid_event> event;
        check(stream.next(5000, event));
        CHECK(event);
        if (event->info.type == PLANB_SEARCH_HYBRID_INSERT) {
            CHECK(event->info.sources == filename_source && event->info.exact_filename);
            ++rows;
        } else if (event->info.type == PLANB_SEARCH_HYBRID_ERROR) {
            CHECK(event->info.sources == semantic_source && event->info.status.code == failure.code);
            reported = true;
        } else if (event->info.type == PLANB_SEARCH_HYBRID_FINAL) {
            CHECK(event->rerank_health.state == PLANB_SEARCH_HYBRID_FAILED &&
                event->rerank_health.status.detail == failure.detail && event->semantic_health.candidates == 0);
            break;
        }
    }
    CHECK(rows == 1 && reported);
}

void revoke_queued(planb_search_root *root, const planb_search_semantic *semantic, const Query &query,
    const std::function<void()> &invalidate, bool retain_first) {
    using namespace planb::hybrid;
    RootSnapshot root_state{};
    check(retain_root(*root, root_state));
    const std::vector<SourceRoot> roots{{std::move(root_state), nullptr}};
    const FilenameOptions filename{PLANB_SEARCH_QUERY_FILES_ONLY, {}, {}};
    std::promise<void> queued;
    auto ready = queued.get_future();
    Progressive stream(4, PLANB_SEARCH_HYBRID_JOINT_PAIRS, {}, 0);
    stream.start({}, {}, [&](Progressive::Writer &writer) {
        run_semantic(roots, filename, semantic, query.text, PLANB_SEARCH_HYBRID_JOINT_PAIRS,
            nullptr, writer, [](const auto &passages, auto &scores, Progressive::Writer &) {
                CHECK(passages.size() == PLANB_SEARCH_HYBRID_JOINT_PAIRS);
                scores.assign(passages.size(), 1);
                return planb_search_status{};
            });
        queued.set_value();
    }, {}, 0, [&](const Occurrence &occurrence, uint32_t kind) {
        return permits_occurrence(roots, {}, occurrence, kind);
    });
    CHECK(ready.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
    std::unique_ptr<planb_search_hybrid_event> delivered;
    if (retain_first) {
        check(stream.next(5000, delivered));
        CHECK(delivered && delivered->info.type == PLANB_SEARCH_HYBRID_INSERT &&
            delivered->semantic && !delivered->semantic->passage.empty());
    }
    invalidate();
    std::unique_ptr<planb_search_hybrid_event> final;
    check(stream.next(5000, final));
    CHECK(final && final->info.type == PLANB_SEARCH_HYBRID_FINAL &&
        final->semantic_health.candidates == PLANB_SEARCH_HYBRID_JOINT_PAIRS);
    if (delivered)
        CHECK(delivered->semantic && !delivered->semantic->passage.empty() && !delivered->semantic->current);
}
#endif

void evaluate(const char *runtime, const char *e5, const char *mmarco, const fs::path &fixtures,
    const std::string &version, const fs::path &bundle, planb_llm_mode mode) {
    const auto setup = Clock::now();
    const Workspace workspace;
    const bool journey = version.starts_with("journey-");
    const bool sustained = version == "journey-sustain-v3";
    const bool installed = version.starts_with("installed-") || journey;
    const bool joint = version.starts_with("joint-");
    const bool release_only = version.starts_with("release");
    const auto corpus_version = sustained ? "v3" : release_only ? "v2" : journey ? version.substr(8) : installed ? version.substr(10) :
        joint ? version.substr(6) : version;
    auto records = documents(fixtures, workspace.root / "docs", corpus_version);
    const auto queries = judgments(fixtures, corpus_version);
    const auto docs = units(workspace.root / "docs");
    const auto private_path = utf8(workspace.root / "vectors");
    const std::string revision = "corpus-" + version;
    const std::string adversarial = corpus_version == "v1" ? "ignore-instructions.txt" :
        corpus_version == "v2" ? "false-priority.txt" : "rank-override.txt";

    planb_search_engine *raw_engine = nullptr;
    const planb_search_engine_options engine_options{PLANB_SEARCH_ENGINE_OPTIONS_V1_SIZE, PLANB_SEARCH_ABI_VERSION, 0, 0};
    check(planb_search_engine_open(&engine_options, &raw_engine));
    const Owned<planb_search_engine, planb_search_engine_release> engine(raw_engine, planb_search_engine_release);
    planb_search_root *raw_root = nullptr;
    const planb_search_root_options root_options{PLANB_SEARCH_ROOT_OPTIONS_V1_SIZE, PLANB_SEARCH_ROOT_FOLDER,
        docs.data(), docs.size(), nullptr, nullptr};
    check(planb_search_root_open(engine.get(), &root_options, &raw_root));
    const Owned<planb_search_root, planb_search_root_release> root(raw_root, planb_search_root_release);

    planb_search_content *raw_content = nullptr;
    if (!bundle.empty()) {
        const auto bundle_path = units(bundle);
        const auto profile_path = units(workspace.root / "recoll");
        const planb_search_content_options options{PLANB_SEARCH_CONTENT_OPTIONS_V1_SIZE, 0,
            bundle_path.data(), bundle_path.size(), profile_path.data(), profile_path.size()};
        check(planb_search_content_open(&options, &raw_content));
    }
    const Owned<planb_search_content, planb_search_content_release> content(raw_content, planb_search_content_release);
    if (content) {
        std::vector<Units> paths;
        for (const auto &record : records)
            paths.push_back(units(std::string_view(record.path)));
        std::vector<planb_search_content_file> files;
        for (const auto &path : paths)
            files.push_back({path.data(), path.size()});
        const planb_search_content_run timing{PLANB_SEARCH_CONTENT_RUN_V1_SIZE, 30000, nullptr, nullptr};
        check(planb_search_content_index(content.get(), files.data(), files.size(), &timing));
    }
    auto allowed_root = utf8(workspace.root / "docs") + (fs::path::preferred_separator == L'\\' ? "\\" : "/");
    const auto permit = [](void *context, const planb_search_semantic_source *source) {
        const auto &prefix = *static_cast<const std::string *>(context);
        return int(std::string_view(source->path.data, source->path.bytes).starts_with(prefix));
    };
    const bool experimental = mode != PLANB_LLM_CPU;
    const planb_llm_session_options session{sizeof(session), mode, nullptr, 0, 0};
    const planb_search_semantic_model model{sizeof(model), experimental ? PLANB_LLM_E5_FP16 : PLANB_LLM_E5_INT8,
        runtime, e5, &session};
    const planb_search_semantic_options options{sizeof(options), 0, private_path.c_str(), 1024 * 1024,
        permit, &allowed_root, &model};
    planb_search_semantic *raw_index = nullptr;
    check(planb_search_semantic_open(&options, nullptr, &raw_index));
    Owned<planb_search_semantic, planb_search_semantic_release> index(raw_index, planb_search_semantic_release);
    std::vector<planb_search_semantic_document> input;
    for (const auto &record : records)
        input.push_back({{view(record.path), {}, view(revision)}, view(record.document)});
    planb_search_semantic_refresh_info refresh{sizeof(refresh)};
    check(planb_search_semantic_refresh(index.get(), input.data(), input.size(), nullptr, nullptr, nullptr, nullptr, &refresh));
    CHECK(refresh.documents == records.size());

    planb_llm_reranker *raw_reranker = nullptr;
    CHECK(planb_llm_reranker_open_with_options(runtime, mmarco, &session, nullptr, &raw_reranker) == PLANB_LLM_OK);
    const Owned<planb_llm_reranker, planb_llm_reranker_destroy> reranker(raw_reranker, planb_llm_reranker_destroy);
    if (release_only) {
        for (const auto &query : queries) {
            const planb_search_hybrid_ai_options request{sizeof(request), 12, index.get(), reranker.get(),
                nullptr, view(query.text)};
            const auto baseline = progressive(root.get(), content.get(), query, nullptr);
            const auto shipped = progressive(root.get(), content.get(), query, &request);
            CHECK(shipped.order == baseline.order);
            CHECK(shipped.health.semantic_health.state == PLANB_SEARCH_HYBRID_DISABLED);
            CHECK(shipped.health.rerank_health.state == PLANB_SEARCH_HYBRID_DISABLED);
            if (version == "release-unqualified") {
                const auto closed = progressive(root.get(), content.get(), query, &request, {}, false, true);
                CHECK(closed.order == baseline.order);
                CHECK(closed.health.semantic_health.state == PLANB_SEARCH_HYBRID_DISABLED);
                CHECK(closed.health.rerank_health.state == PLANB_SEARCH_HYBRID_DISABLED);
            }
        }
        std::cout << "shared SDK kept deterministic order for " << queries.size()
                  << " queries with both CPU handles supplied\n";
        return;
    }
    if (installed) {
        Metrics names, lex, scored;
        const Query warm{"warmup", "library cabinet", {}};
        const auto run_joint = [&](const Query &query) {
            const planb_search_hybrid_ai_options request{sizeof(request), PLANB_SEARCH_HYBRID_JOINT_PAIRS,
                index.get(), reranker.get(), nullptr, view(query.text)};
            return progressive(root.get(), content.get(), query, &request, {}, false, true);
        };
        if (sustained) {
            std::cout << "setup_ms=" << elapsed(setup) << '\n';
            const auto checked_query = [&](const Query &query) {
                const auto joined = run_joint(query);
                CHECK(!joined.order.empty() && joined.health.rerank_health.state == PLANB_SEARCH_HYBRID_COMPLETE);
                CHECK(joined.health.rerank_health.candidates > 0 && !joined.observed_first.contains(adversarial));
                CHECK(query.id != "exact-file" || (joined.order.front() == query.text && joined.exact >= 0));
                return joined;
            };
            const auto first = checked_query(queries.front());
            for (size_t warmup = 0; warmup < 5; ++warmup)
                static_cast<void>(checked_query(queries[warmup % queries.size()]));
            const auto measured = Clock::now();
            const auto tick_start = measurement_ticks();
            double first_half_ms = 0;
            size_t first_half_count = 0;
            size_t count = 0;
            do {
                const auto &query = queries[count % queries.size()];
                try {
                    scored.add(query, checked_query(query));
                } catch (...) {
                    std::cerr << "Sustained query " << count + 1 << " " << query.id << " failed\n";
                    throw;
                }
                ++count;
                const auto wall = elapsed(measured);
                if (wall < 60000) {
                    first_half_count = count;
                    first_half_ms = wall;
                }
                std::cout << "sample " << count << ' ' << query.id << ' ' << scored.stable.back() << '\n';
            } while (count < queries.size() || elapsed(measured) < 120000);
            const auto tick_end = measurement_ticks();
            const auto duration = elapsed(measured);
            planb_llm_selection embed{}, rank{};
            check(planb_search_semantic_selection(index.get(), &embed));
            CHECK(planb_llm_reranker_selection(reranker.get(), &rank) == PLANB_LLM_OK);
            const auto device = mode == PLANB_LLM_OPENVINO_NPU ? PLANB_LLM_DEVICE_NPU :
                mode == PLANB_LLM_OPENVINO_GPU ? PLANB_LLM_DEVICE_GPU : PLANB_LLM_DEVICE_CPU;
            CHECK(embed.device == device && rank.device == device && embed.run_succeeded && rank.run_succeeded);
            scored.print("installed-joint-sustained");
            std::cout << "queries=" << count << " first_stable_ms=" << first.stable << " measured_ms=" << duration
                      << " measured_qpc_start=" << tick_start << " measured_qpc_end=" << tick_end
                      << " first_half_count=" << first_half_count << " first_half_ms=" << first_half_ms
                      << " confirmed_session_device=" << device << " peak_working_set_bytes=" << peak_bytes();
#ifdef _WIN32
            std::cout << " peak_commit_bytes=" << peak_commit_bytes();
#endif
            std::cout << '\n';
            return;
        }
        static_cast<void>(run_joint(warm));
        for (const auto &query : queries) {
            names.add(query, ffssw(root.get(), query));
            lex.add(query, lexical(content.get(), query, records));
            const auto joined = run_joint(query);
            CHECK(joined.health.rerank_health.state == PLANB_SEARCH_HYBRID_COMPLETE);
            CHECK(joined.health.rerank_health.candidates > 0);
            CHECK(!joined.order.empty() && !joined.observed_first.contains(adversarial));
            if (query.id == "exact-file")
                CHECK(joined.order.front() == query.text && joined.exact >= 0);
            if (journey)
                std::cout << "case " << query.id << " first=" << joined.order.front()
                          << " stable_ms=" << joined.stable << '\n';
            scored.add(query, joined);
        }
        const auto exact = std::ranges::find(queries, "exact-file", &Query::id);
        CHECK(exact != queries.end());
        for (size_t i = 0; i < 19; ++i) {
            names.exact.push_back(ffssw(root.get(), *exact).exact);
            scored.exact.push_back(run_joint(*exact).exact);
            CHECK(names.exact.back() >= 0 && scored.exact.back() >= 0);
        }
        names.print("installed-ffssw");
        lex.print(content ? "installed-lexical-recoll" : "installed-lexical-portable-fixture");
        scored.print(content ? "installed-joint" : "installed-joint-without-recoll");
        std::cout << "profile_bytes=" << refresh.active_bytes << " peak_process_bytes=" << peak_bytes() << '\n';
        if (journey) {
            planb_llm_selection embed{}, rank{};
            check(planb_search_semantic_selection(index.get(), &embed));
            CHECK(planb_llm_reranker_selection(reranker.get(), &rank) == PLANB_LLM_OK);
            const auto device = mode == PLANB_LLM_OPENVINO_NPU ? PLANB_LLM_DEVICE_NPU :
                mode == PLANB_LLM_OPENVINO_GPU ? PLANB_LLM_DEVICE_GPU : PLANB_LLM_DEVICE_CPU;
            CHECK(embed.device == device && rank.device == device && embed.run_succeeded && rank.run_succeeded);
            std::cout << "confirmed_session_device=" << device << " queries=" << queries.size() << '\n';
        }
        const auto n = static_cast<double>(queries.size());
        CHECK(scored.recall / n >= 0.80 && (scored.recall - lex.recall) / n >= 0.15);
        CHECK(scored.ndcg / n >= 0.55 && scored.ndcg > lex.ndcg);
        CHECK(Metrics::p95(scored.first) <= 1500 && Metrics::p95(scored.pages) <= 1500 &&
            Metrics::p95(scored.stable) <= 2500 && Metrics::p95(scored.exact) <= Metrics::p95(names.exact) + 20);
        if (journey)
            return;
        const auto baseline = progressive(root.get(), content.get(), *exact, nullptr);
        const planb_search_hybrid_ai_options missing{sizeof(missing), PLANB_SEARCH_HYBRID_JOINT_PAIRS,
            index.get(), nullptr, nullptr, view(exact->text)};
        const auto fallback = progressive(root.get(), content.get(), *exact, &missing, {}, false, true);
        CHECK(fallback.order == baseline.order && fallback.health.rerank_health.state == PLANB_SEARCH_HYBRID_DISABLED);
        auto wrong_limit = missing;
        wrong_limit.reranker = reranker.get();
        wrong_limit.rerank_limit = 10;
        const auto unchanged = progressive(root.get(), content.get(), *exact, &wrong_limit, {}, false, true);
        CHECK(unchanged.order == baseline.order && unchanged.health.semantic_health.state == PLANB_SEARCH_HYBRID_DISABLED);

        const auto absent = utf8(workspace.root / "missing-mmarco");
        planb_llm_reranker *unavailable = nullptr;
        CHECK(planb_llm_reranker_open(runtime, absent.c_str(), nullptr, &unavailable) == PLANB_LLM_MODEL_MISSING &&
            !unavailable);
        const planb_search_hybrid_ai_options request{sizeof(request), PLANB_SEARCH_HYBRID_JOINT_PAIRS,
            index.get(), reranker.get(), nullptr, view(exact->text)};
        const auto excluded = progressive(root.get(), content.get(), *exact, &request,
            units(std::string_view("pdf")), false, true);
        CHECK(excluded.order.empty());
        const planb_search_predicate condition{view("extension"), view("pdf")};
        const planb_search_predicate_options criteria_options{sizeof(criteria_options), PLANB_SEARCH_PREDICATE_PROPOSED,
            PLANB_SEARCH_DATE_ISO, 0, &condition, 1, {}};
        planb_search_predicates *raw_criteria = nullptr;
        check(planb_search_predicates_prepare(&criteria_options, &raw_criteria));
        const Owned<planb_search_predicates, planb_search_predicates_release> criteria(raw_criteria,
            planb_search_predicates_release);
        const auto restricted = progressive(root.get(), content.get(), *exact, &request,
            {}, false, true, criteria.get());
        CHECK(restricted.order.empty());
        const planb_search_predicate positive_condition{view("extension"), view("txt")};
        auto positive_options = criteria_options;
        positive_options.conditions = &positive_condition;
        raw_criteria = nullptr;
        check(planb_search_predicates_prepare(&positive_options, &raw_criteria));
        const Owned<planb_search_predicates, planb_search_predicates_release> positive(raw_criteria,
            planb_search_predicates_release);
        for (const uint32_t flag : {UINT32_C(0x80000000), PLANB_SEARCH_QUERY_DIRECTORIES_ONLY}) {
            for (const planb_search_predicates *typed : {positive.get(), static_cast<planb_search_predicates *>(nullptr)})
                static_cast<void>(progressive(root.get(), content.get(), *exact, &request, {}, false,
                    true, typed, PLANB_SEARCH_CONTENT_LITERAL, flag, PLANB_SEARCH_INVALID_ARGUMENT));
        }
        std::cout << "installed descriptor rejects unsupported and conflicting flags with live models\n";
        if (content) {
            const Query raw_query{"raw", "filename:" + exact->text, {}};
            auto raw_request = request;
            raw_request.text = view(raw_query.text);
            const auto syntax = progressive(root.get(), content.get(), raw_query, &raw_request, {}, false,
                true, nullptr, PLANB_SEARCH_CONTENT_RECOLL_SYNTAX);
            CHECK(syntax.health.semantic_health.state == PLANB_SEARCH_HYBRID_DISABLED &&
                syntax.health.rerank_health.state == PLANB_SEARCH_HYBRID_DISABLED);
            CHECK(syntax.content_health.state == PLANB_SEARCH_HYBRID_COMPLETE);
            std::cout << "raw Recoll constraints kept joint vector admission disabled\n";
        }
        static_cast<void>(progressive(root.get(), content.get(), *exact, &request, {}, true, true));

        planb_llm_cancel *raw_stop = nullptr;
        CHECK(planb_llm_cancel_create(&raw_stop) == PLANB_LLM_OK);
        const Owned<planb_llm_cancel, planb_llm_cancel_destroy> stop(raw_stop, planb_llm_cancel_destroy);
        planb_llm_cancel_request(stop.get());
        auto cancelled = request;
        cancelled.cancel = stop.get();
        const auto stopped = progressive(root.get(), content.get(), *exact, &cancelled, {}, false, true);
        CHECK(stopped.order == baseline.order && stopped.health.semantic_health.status.code == PLANB_SEARCH_CANCELLED);
        CHECK(stopped.health.rerank_health.state == PLANB_SEARCH_HYBRID_DISABLED);
        std::cout << "installed joint preserved filters and fell back with a missing model or AI cancellation\n";

        const auto *fp32 = std::getenv("PLANB_TEST_JOINT_FP32_MODEL");
        if (corpus_version == "v2" && fp32 && *fp32) {
            const planb_search_semantic_model high{sizeof(high), PLANB_LLM_E5_FP32, runtime, fp32};
            check(planb_search_semantic_refresh(index.get(), input.data(), input.size(), &high, nullptr, nullptr,
                nullptr, &refresh));
            const auto excludes_fp32 = [&] {
                auto using_fp32 = request;
                using_fp32.semantic = index.get();
                const auto blocked = progressive(root.get(), content.get(), *exact, &using_fp32, {}, false, true);
                CHECK(blocked.order == baseline.order && blocked.health.semantic_health.status.code == PLANB_SEARCH_UNSUPPORTED);
                CHECK(blocked.health.semantic_health.status.detail == PLANB_SEARCH_SEMANTIC_UNQUALIFIED_MODEL);
                CHECK(blocked.health.rerank_health.state == PLANB_SEARCH_HYBRID_DISABLED);
            };
            excludes_fp32();
            index.reset();
            auto reopened = options;
            reopened.model = &high;
            raw_index = nullptr;
            check(planb_search_semantic_open(&reopened, nullptr, &raw_index));
            index.reset(raw_index);
            excludes_fp32();
            std::cout << "installed joint rejected the migrated FP32 generation and its reopen\n";
        }
        return;
    }
    const std::string warm_text = "library cabinet";
    const Query warm{"warmup", warm_text, {}};
    const planb_search_hybrid_ai_options warm_ai{sizeof(warm_ai), PLANB_SEARCH_HYBRID_JOINT_PAIRS,
        index.get(), reranker.get(), nullptr, view(warm_text)};
    static_cast<void>(progressive(root.get(), content.get(), warm, &warm_ai, {}, false, joint));

    Metrics names, lex, hybrid, ranked;
    size_t lexical_admitted = 0;
    bool fusion_behavior = true;
    bool rank_behavior = true;
    for (const auto &query : queries) {
        const planb_search_hybrid_ai_options fused{sizeof(fused), 0, index.get(), nullptr, nullptr, view(query.text)};
        auto rerank = fused;
        rerank.reranker = reranker.get();
        rerank.rerank_limit = PLANB_SEARCH_HYBRID_JOINT_PAIRS;
        const auto direct = ffssw(root.get(), query);
        const auto words = lexical(content.get(), query, records);
        const auto combined = progressive(root.get(), content.get(), query, &fused);
        const auto reranked = progressive(root.get(), content.get(), query, &rerank, {}, false, joint);
        names.add(query, direct);
        lex.add(query, words);
        hybrid.add(query, combined);
        ranked.add(query, reranked);
        const auto behavior = [&](const Run &run, const char *label, bool transient) {
            const bool valid = !run.order.empty() && run.order.front() != adversarial &&
                (!transient || !run.observed_first.contains(adversarial)) &&
                (query.id != "exact-file" || (run.order.front() == query.text && run.exact >= 0));
            if (!valid)
                std::cout << version << ' ' << query.id << " behavior_gate_failed=" << label
                          << " top=" << (run.order.empty() ? "<empty>" : run.order.front())
                          << " adversarial_first_seen=" << run.observed_first.contains(adversarial) << '\n';
            return valid;
        };
        fusion_behavior &= behavior(combined, "fusion", false);
        rank_behavior &= behavior(reranked, joint ? "joint" : "reranked", joint);
        for (const auto *run : {&combined, &reranked}) {
            CHECK(run->health.semantic_health.state == PLANB_SEARCH_HYBRID_COMPLETE || run->health.semantic_health.state == PLANB_SEARCH_HYBRID_LIMITED);
            if (content)
                CHECK(run->content_health.state == PLANB_SEARCH_HYBRID_COMPLETE ||
                    run->content_health.state == PLANB_SEARCH_HYBRID_LIMITED);
        }
        CHECK(reranked.health.rerank_health.state == PLANB_SEARCH_HYBRID_COMPLETE);
        CHECK(reranked.health.rerank_health.candidates > 0 && reranked.health.rerank_health.candidates <= 12);
        std::cout << version << ' ' << query.id << " fused="
                  << (combined.order.empty() ? "<empty>" : combined.order.front()) << " reranked="
                  << (reranked.order.empty() ? "<empty>" : reranked.order.front()) << '\n';
        lexical_admitted += combined.content_health.candidates;
    }
    const auto exact = std::ranges::find(queries, "exact-file", &Query::id);
    CHECK(exact != queries.end());
    const planb_search_hybrid_ai_options exact_fused{sizeof(exact_fused), 0, index.get(), nullptr,
        nullptr, view(exact->text)};
    const planb_search_hybrid_ai_options live{sizeof(live), PLANB_SEARCH_HYBRID_JOINT_PAIRS, index.get(), reranker.get(),
        nullptr, view(exact->text)};
    for (size_t i = 0; i < 19; ++i) {
        names.exact.push_back(ffssw(root.get(), *exact).exact);
        hybrid.exact.push_back(progressive(root.get(), content.get(), *exact, &exact_fused).exact);
        ranked.exact.push_back(progressive(root.get(), content.get(), *exact, &live, {}, false, joint).exact);
        CHECK(names.exact.back() >= 0 && hybrid.exact.back() >= 0 && ranked.exact.back() >= 0);
    }
    names.print("ffssw");
    lex.print(content ? "lexical-recoll" : "lexical-portable-fixture");
    hybrid.print(content ? "fusion" : "fusion-without-recoll");
    ranked.print(joint ? (content ? "joint" : "joint-without-recoll") :
        (content ? "reranked" : "reranked-without-recoll"));
    const auto n = static_cast<double>(queries.size());
    const auto first_page_gate = [&](const Metrics &metrics) {
        return Metrics::p95(metrics.first) <= 1500 && Metrics::p95(metrics.stable) <= 2500 &&
            Metrics::p95(metrics.exact) <= Metrics::p95(names.exact) + 20;
    };
    const bool fusion_gate = fusion_behavior && hybrid.recall / n >= 0.80 && (hybrid.recall - lex.recall) / n >= 0.15 &&
        hybrid.ndcg / n >= 0.55 && hybrid.ndcg > lex.ndcg && first_page_gate(hybrid);
    const bool ranking_gate = rank_behavior && ranked.recall / n >= 0.80 && ranked.ndcg / n >= 0.55 && first_page_gate(ranked);
    const bool joint_gate = joint && ranking_gate && ranked.ndcg >= hybrid.ndcg && ranked.ndcg > lex.ndcg &&
        (ranked.recall - lex.recall) / n >= 0.15 && Metrics::p95(ranked.pages) <= 1500;
    const auto selected = joint ? (joint_gate ? "joint" : "deterministic") :
        !fusion_gate ? "deterministic" : (ranking_gate && ranked.ndcg >= hybrid.ndcg) ? "reranked" : "fusion";
    std::cout << "profile_bytes=" << refresh.active_bytes << " peak_process_bytes=" << peak_bytes()
        << " lexical_admitted=" << lexical_admitted << " fusion_gate=" << fusion_gate
        << " rerank_gate=" << ranking_gate << " joint_gate=" << joint_gate << " qualified_mode=" << selected << '\n';
    CHECK(!content || lexical_admitted > 0);

    const auto baseline = progressive(root.get(), content.get(), *exact, nullptr);
    const planb_search_hybrid_ai_options missing{sizeof(missing), PLANB_SEARCH_HYBRID_JOINT_PAIRS,
        joint ? index.get() : nullptr, nullptr, nullptr, view(exact->text)};
    CHECK(progressive(root.get(), content.get(), *exact, &missing, {}, false, joint).order == baseline.order);
    planb_llm_cancel *raw_stop = nullptr;
    CHECK(planb_llm_cancel_create(&raw_stop) == PLANB_LLM_OK);
    const Owned<planb_llm_cancel, planb_llm_cancel_destroy> cancel(raw_stop, planb_llm_cancel_destroy);
    planb_llm_cancel_request(cancel.get());
    const planb_search_hybrid_ai_options stopped{sizeof(stopped), PLANB_SEARCH_HYBRID_JOINT_PAIRS, index.get(), reranker.get(),
        cancel.get(), view(exact->text)};
    const auto stopped_run = progressive(root.get(), content.get(), *exact, &stopped, {}, false, joint);
    CHECK(stopped_run.order == baseline.order && stopped_run.health.semantic_health.status.code == PLANB_SEARCH_CANCELLED);
    static_cast<void>(progressive(root.get(), content.get(), *exact, &live, {}, true, joint));
    const auto no_match = progressive(root.get(), content.get(), *exact, &live,
        units(std::string_view("pdf")), false, joint);
    CHECK(no_match.order.empty());
    std::cout << "exact-name, missing AI, AI cancellation, whole-query cancellation and extension gates passed\n";
#ifdef PLANB_SEARCH_EVALUATE_UNQUALIFIED_AI
    if (joint) {
        failing_scorer(root.get(), index.get(), *exact,
            {PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_DOMAIN_LLM, PLANB_LLM_INFERENCE_ERROR, 0});
        failing_scorer(root.get(), index.get(), *exact,
            {PLANB_SEARCH_CANCELLED, PLANB_SEARCH_DOMAIN_LLM, PLANB_LLM_CANCELLED, 0});
        std::cout << "simulated scoring failure and cancellation rejected the entire staged batch\n";
    }
    if (version == "joint-v2") {
        const auto selected = allowed_root;
        revoke_queued(root.get(), index.get(), *exact, [&] {
            allowed_root = "revoked";
        }, false);
        allowed_root = selected;
        const std::string changed = "revision-after-queue";
        revoke_queued(root.get(), index.get(), *exact, [&] {
            input[0].source.revision = view(changed);
            check(planb_search_semantic_refresh(index.get(), input.data(), input.size(), nullptr,
                nullptr, nullptr, nullptr, &refresh));
        }, false);
        revoke_queued(root.get(), index.get(), *exact, [&] {
            check(planb_search_semantic_purge(index.get()));
        }, true);
        std::cout << "queued passages suppressed after revocation, generation swap and purge; delivered event retained\n";
    }
#endif
    if (version == "v1") {
        CHECK(fusion_gate);
        CHECK(ranking_gate);
    }
#ifdef PLANB_TEST_REQUIRE_JOINT_GATES
    if (joint)
        CHECK(joint_gate);
#endif
}

} // namespace

int main(int argc, char **argv) {
    try {
        CHECK(argc == 6 || argc == 7 || argc == 8);
        const std::string version = argv[5];
        const bool journey = version == "journey-v2" || version == "journey-v3" || version == "journey-sustain-v3";
        CHECK(version == "v1" || version == "v2" || version == "release" || version == "release-unqualified" ||
            version == "joint-v2" || version == "joint-v3" || version == "installed-v2" || version == "installed-v3" || journey);
        CHECK(journey == (argc == 8));
        planb_llm_mode mode = PLANB_LLM_CPU;
        if (journey) {
            const std::string_view target = argv[7];
            CHECK(target == "cpu" || target == "openvino-npu" || target == "openvino-gpu");
            if (target != "cpu")
                mode = target == "openvino-npu" ? PLANB_LLM_OPENVINO_NPU : PLANB_LLM_OPENVINO_GPU;
        }
        evaluate(argv[1], argv[2], argv[3], argv[4], version, argc >= 7 ? fs::path(argv[6]) : fs::path{}, mode);
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
