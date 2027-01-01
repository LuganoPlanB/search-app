// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <planb/predicates.h>
#include <planb/search.hpp>
#include <planb/semantic.h>

#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;

template<class T, void (*Release)(T*)>
using Owner = std::unique_ptr<T, decltype(Release)>;

void check(planb_search_status status) { planb::search::detail::check(status); }

void check(planb_llm_status status) {
    if (status != PLANB_LLM_OK)
        throw std::runtime_error(planb_llm_status_string(status));
}

std::string bytes(const std::u8string& text) { return {text.begin(), text.end()}; }

std::vector<uint16_t> units(const fs::path& path) {
    const auto text = path.u16string();
    return {text.begin(), text.end()};
}

planb_search_utf8_view view(std::string_view text) { return {text.data(), text.size()}; }

std::string copy(planb_search_utf8_view view) {
    return view.data ? std::string(view.data, view.bytes) : std::string{};
}

using Content = Owner<planb_search_content, planb_search_content_release>;

Content content(const fs::path& bundle, const fs::path& profile) {
    if (bundle.empty())
        return {nullptr, planb_search_content_release};
    const auto package = units(bundle);
    const auto directory = units(profile / "recoll");
    const planb_search_content_options options{sizeof(options), 0,
        package.data(), package.size(), directory.data(), directory.size()};
    planb_search_content* raw = nullptr;
    check(planb_search_content_open(&options, &raw));
    return {raw, planb_search_content_release};
}

int fixture_access(void* context, const planb_search_semantic_source* source) noexcept {
    try {
        if (source->member.bytes)
            return 0;
        const auto text = copy(source->path);
        const fs::path path(std::u8string(text.begin(), text.end()));
        const auto relative = fs::relative(path, *static_cast<const fs::path*>(context));
        // The script holds this fixture unchanged between each refresh and
        // comparison. The SDK also checks OS access to the outer file.
        return !relative.empty() && !relative.is_absolute() && *relative.begin() != ".." &&
            fs::is_regular_file(path);
    } catch (...) {
        return 0;
    }
}

struct Row {
    uint64_t anchor;
    std::string path;
    std::string url;
    std::string member;
    std::string passage;
};

// Each field is UTF-8 encoded as hex. The reference needs no app JSON code.
void field(std::string_view value) {
    constexpr char digits[] = "0123456789abcdef";
    for (unsigned char ch : value)
        std::cout << digits[ch >> 4] << digits[ch & 15];
}

void rows(planb_search_hybrid_query* query, bool use_content, bool use_ai) {
    std::vector<Row> current;
    for (;;) {
        planb_search_hybrid_event* raw = nullptr;
        const auto next = planb_search_hybrid_next(query, 10000, &raw);
        if (next.code == PLANB_SEARCH_TIMED_OUT)
            continue;
        check(next);
        const Owner<planb_search_hybrid_event, planb_search_hybrid_event_release> event(raw,
            planb_search_hybrid_event_release);
        if (!event)
            throw std::runtime_error("SDK cursor ended before FINAL");
        planb_search_hybrid_event_info item{};
        item.size = sizeof(item);
        check(planb_search_hybrid_event_get(event.get(), &item));
        if (item.type == PLANB_SEARCH_HYBRID_ERROR)
            check(item.status);
        if (item.type == PLANB_SEARCH_HYBRID_FINAL) {
            if (item.filename_health.state != PLANB_SEARCH_HYBRID_COMPLETE ||
                item.filename_health.status.code != PLANB_SEARCH_OK ||
                (use_content && (item.content_health.state != PLANB_SEARCH_HYBRID_COMPLETE ||
                                 item.content_health.status.code != PLANB_SEARCH_OK)))
                throw std::runtime_error("SDK reference finished with incomplete deterministic coverage");
            if (use_ai) {
                planb_search_hybrid_ai_event_info ai{};
                ai.size = sizeof(ai);
                check(planb_search_hybrid_event_get_ai(event.get(), &ai));
                const bool bounded = ai.semantic_health.state == PLANB_SEARCH_HYBRID_LIMITED &&
                                     ai.semantic_health.candidates == PLANB_SEARCH_HYBRID_JOINT_PAIRS;
                if ((ai.semantic_health.state != PLANB_SEARCH_HYBRID_COMPLETE && !bounded) ||
                    ai.semantic_health.status.code != PLANB_SEARCH_OK ||
                    ai.rerank_health.state != PLANB_SEARCH_HYBRID_COMPLETE ||
                    ai.rerank_health.status.code != PLANB_SEARCH_OK ||
                    !ai.rerank_health.candidates)
                    throw std::runtime_error("SDK reference did not execute joint scoring");
            }
            break;
        }
        if (item.type == PLANB_SEARCH_HYBRID_REORDER) {
            if (current.at(item.previous_position).anchor != item.anchor)
                throw std::runtime_error("SDK reordered an unexpected anchor");
            const auto prior = current.begin() + item.previous_position;
            auto row = std::move(*prior);
            current.erase(prior);
            current.insert(current.begin() + item.position, std::move(row));
        } else {
            const std::u16string path(item.path, item.path + item.path_units);
            Row row{item.anchor, bytes(fs::path(path).generic_u8string()),
                copy(item.content.url), copy(item.content.ipath), {}};
            if (use_ai && (item.sources & PLANB_SEARCH_HYBRID_SEMANTIC)) {
                planb_search_hybrid_ai_event_info ai{};
                ai.size = sizeof(ai);
                check(planb_search_hybrid_event_get_ai(event.get(), &ai));
                row.passage = copy(ai.semantic.passage);
            }
            if (item.type == PLANB_SEARCH_HYBRID_INSERT)
                current.insert(current.begin() + item.position, std::move(row));
            else if (item.type == PLANB_SEARCH_HYBRID_ENRICH)
                current.at(item.position) = std::move(row);
        }
    }
    for (const auto& row : current) {
        field(row.path);
        std::cout << '\t';
        field(row.url);
        std::cout << '\t';
        field(row.member);
        std::cout << '\t';
        field(row.passage);
        std::cout << '\n';
    }
}

void read(std::vector<fs::path>& args) {
    auto& watched = args[1];
    const auto engine = planb::search::engine::open(PLANB_SEARCH_CAP_HYBRID);
    const auto path = units(watched);
    const planb_search_root_options folder{sizeof(folder), PLANB_SEARCH_ROOT_FOLDER,
        path.data(), path.size(), nullptr, nullptr};
    const auto root = planb::search::root::open(engine, folder);
    if (root.partial())
        throw std::runtime_error("SDK reference folder scan is partial");
    const auto recoll = content(args[3], args[2]);
    const bool joint = !args[7].empty();
    Owner<planb_search_semantic, planb_search_semantic_release> semantic(nullptr, planb_search_semantic_release);
    Owner<planb_llm_reranker, planb_llm_reranker_destroy> reranker(nullptr, planb_llm_reranker_destroy);
    if (joint) {
        planb_llm_mode mode = PLANB_LLM_CPU;
        if (args.size() == 10) {
            if (args[9] != "openvino-npu" && args[9] != "openvino-gpu")
                throw std::runtime_error("Invalid explicit SDK comparison device");
            mode = args[9] == "openvino-npu" ? PLANB_LLM_OPENVINO_NPU : PLANB_LLM_OPENVINO_GPU;
        }
        const bool experimental = mode != PLANB_LLM_CPU;
        const planb_llm_session_options session{sizeof(session), mode, nullptr, 0, 0};
        const auto runtime = bytes(args[7].u8string());
        const auto embedding = bytes((args[8] / (experimental ? "e5-fp16" : "e5-int8")).u8string());
        const auto ranking = bytes((args[8] / (experimental ? "mmarco-float" : "mmarco-int8")).u8string());
        const auto* store_name = mode == PLANB_LLM_OPENVINO_NPU ? "semantic-e5-fp16-128-npu" :
            mode == PLANB_LLM_OPENVINO_GPU ? "semantic-e5-fp16-128-gpu" : "semantic";
        const auto store = bytes((args[2] / store_name).u8string());
        const planb_search_semantic_model model{sizeof(model), experimental ? PLANB_LLM_E5_FP16 : PLANB_LLM_E5_INT8,
            runtime.c_str(), embedding.c_str(), &session};
        const planb_search_semantic_options options{sizeof(options), 0, store.c_str(), 512 * 1024 * 1024,
            fixture_access, &watched, &model};
        planb_search_semantic* index = nullptr;
        check(planb_search_semantic_open(&options, nullptr, &index));
        semantic.reset(index);
        planb_llm_reranker* rank = nullptr;
        check(planb_llm_reranker_open_with_options(runtime.c_str(), ranking.c_str(), &session, nullptr, &rank));
        reranker.reset(rank);
    }

    const auto term = bytes(args[4].u8string());
    const auto wide_term = units(args[4]);
    const auto under = bytes(args[5].u8string());
    const auto extension = bytes(args[6].u8string());
    std::vector<planb_search_predicate> conditions{{view("kind"), view("file")}};
    if (!extension.empty())
        conditions.push_back({view("extension"), view(extension)});
    if (!under.empty())
        conditions.push_back({view("under"), view(under)});
    const planb_search_predicate_options filters{sizeof(filters), PLANB_SEARCH_PREDICATE_LITERAL,
        PLANB_SEARCH_DATE_ISO, 0, conditions.data(), conditions.size(), view(term)};
    planb_search_predicates* raw_filters = nullptr;
    check(planb_search_predicates_prepare(&filters, &raw_filters));
    const Owner<planb_search_predicates, planb_search_predicates_release> prepared(raw_filters,
        planb_search_predicates_release);

    const planb_search_query_options filename{sizeof(filename), PLANB_SEARCH_QUERY_IGNORE_CASE,
        wide_term.data(), wide_term.size(), nullptr, 0};
    const planb_search_content_query_options fulltext{sizeof(fulltext), PLANB_SEARCH_CONTENT_LITERAL,
        term.data(), term.size(), 0, 0, 0, 0};
    const planb_search_hybrid_source source{root.get(), recoll.get()};
    const planb_search_hybrid_options query_opts{sizeof(query_opts),
        joint ? PLANB_SEARCH_HYBRID_JOINT_SOURCE_LIMIT : PLANB_SEARCH_HYBRID_LIMIT_MAX,
        8, recoll ? 120000u : 0u, 42, &source, 1, &filename, recoll ? &fulltext : nullptr};
    const planb_search_hybrid_ai_options ai{sizeof(ai), PLANB_SEARCH_HYBRID_JOINT_PAIRS,
        semantic.get(), reranker.get(), nullptr, view(term)};
    planb_search_hybrid_query* raw = nullptr;
    check(planb_search_hybrid_open_predicates(&query_opts, prepared.get(), joint ? &ai : nullptr, &raw));
    const Owner<planb_search_hybrid_query, planb_search_hybrid_release> query(raw, planb_search_hybrid_release);
    rows(query.get(), recoll != nullptr, joint);
}

void sync(const std::vector<fs::path>& args) {
    const auto recoll = content(args[3], args[2]);
    const auto path = units(args[1]);
    const planb_search_content_sync_options options{sizeof(options), PLANB_SEARCH_CONTENT_SYNC_JOURNAL,
        path.data(), path.size(), nullptr, nullptr};
    const planb_search_content_run run{sizeof(run), 120000, nullptr, nullptr};
    planb_search_content_sync_info outcome{};
    outcome.size = sizeof(outcome);
    check(planb_search_content_sync(recoll.get(), &options, &run, &outcome));
    std::cout << outcome.inspected << ' ' << outcome.submitted << ' ' << outcome.removed << ' '
        << outcome.failed << ' ' << outcome.index_commits << '\n';
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
        std::vector<fs::path> args(argv + 1, argv + argc);
        if ((args.size() == 9 || args.size() == 10) && args.front() == "search")
            read(args);
        else if (args.size() == 4 && args.front() == "sync")
            sync(args);
        else
            throw std::runtime_error("Invalid parity fixture arguments");
    } catch (const std::exception& error) {
        std::cerr << "SDK reference: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
