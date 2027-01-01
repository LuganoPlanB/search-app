// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <planb/predicates.h>
#include <planb/search.hpp>
#ifdef PLANB_EXAMPLE_BOTPSY
#include <planb/commands.h>
#endif

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;
using Predicates = std::unique_ptr<planb_search_predicates, decltype(&planb_search_predicates_release)>;
using Query = std::unique_ptr<planb_search_hybrid_query, decltype(&planb_search_hybrid_release)>;
using Event = std::unique_ptr<planb_search_hybrid_event, decltype(&planb_search_hybrid_event_release)>;

void check(planb_search_status status) {
    if (status.code != PLANB_SEARCH_OK)
        throw planb::search::error(status);
}

Predicates prepare(const planb_search_predicate_options& options) {
    planb_search_predicates* raw = nullptr;
    check(planb_search_predicates_prepare(&options, &raw));
    return Predicates(raw, planb_search_predicates_release);
}

Predicates literal() {
    const planb_search_predicate_options options{sizeof(options),
        PLANB_SEARCH_PREDICATE_PROPOSED, PLANB_SEARCH_DATE_ISO, 0,
        nullptr, 0, {"quarterly", 9}};
    return prepare(options);
}

#ifdef PLANB_EXAMPLE_BOTPSY
void check_llm(planb_llm_status status) {
    if (status != PLANB_LLM_OK)
        throw std::runtime_error(planb_llm_status_string(status));
}

Predicates propose(const fs::path& model) {
    const auto model_path = fs::canonical(model).u8string();
    planb_llm_query_parser* raw_parser = nullptr;
    check_llm(planb_llm_query_parser_open(reinterpret_cast<const char*>(model_path.c_str()),
                                        nullptr, &raw_parser));
    const std::unique_ptr<planb_llm_query_parser, decltype(&planb_llm_query_parser_destroy)>
        parser(raw_parser, planb_llm_query_parser_destroy);
    constexpr std::string_view request = "Find PDF files under \"Reports\"";
    const planb_llm_query_options input{sizeof(input), {request.data(), request.size()},
        {"en-US", 5}, {"2026-03-01", 10}, {"UTC", 3}, 60000};
    planb_llm_query_proposal* raw_proposal = nullptr;
    check_llm(planb_llm_query_propose(parser.get(), &input, nullptr, &raw_proposal));
    const std::unique_ptr<planb_llm_query_proposal, decltype(&planb_llm_query_proposal_destroy)>
        proposal(raw_proposal, planb_llm_query_proposal_destroy);
    planb_llm_query_view view{};
    view.size = sizeof(view);
    check_llm(planb_llm_query_proposal_view(proposal.get(), &view));
    if (view.disposition != PLANB_LLM_QUERY_READY || view.count == 0 ||
        view.count > PLANB_SEARCH_PREDICATE_MAX)
        throw std::runtime_error("BotPsy did not produce the example filters");
    std::vector<planb_search_predicate> conditions;
    for (size_t i = 0; i < view.count; ++i) {
        const auto& item = view.conditions[i];
        conditions.push_back({{item.field.data, item.field.bytes},
                              {item.value.data, item.value.bytes}});
    }
    const auto original = view.original_literal;
    const planb_search_predicate_options options{sizeof(options),
        PLANB_SEARCH_PREDICATE_PROPOSED, PLANB_SEARCH_DATE_ISO, 0,
        conditions.data(), conditions.size(), {original.data, original.bytes}};
    return prepare(options);
}
#endif

void exercise(const fs::path& directory, const Predicates& predicates, bool interpreted) {
    planb_search_predicate_preview preview{};
    preview.size = sizeof(preview);
    check(planb_search_predicates_preview(predicates.get(), &preview));
    const auto expected = interpreted ? PLANB_SEARCH_PREDICATE_READY : PLANB_SEARCH_PREDICATE_LITERAL_FALLBACK;
    if (preview.disposition != expected)
        throw std::runtime_error("Unexpected preview disposition");
    if (interpreted &&
        std::string_view(preview.interpreted.data, preview.interpreted.bytes) !=
            "extension=PDF\nkind=file\nunder=Reports\n")
        throw std::runtime_error("Unexpected BotPsy conditions");
    std::cout << std::string_view(preview.interpreted.data, preview.interpreted.bytes) << '\n';

    // This example pre-approves the preview for its synthetic fixture.
    // An interactive host can show it and wait for confirmation here.
    const auto engine = planb::search::engine::open(PLANB_SEARCH_CAP_HYBRID);
    const auto path_text = fs::canonical(directory).u16string();
    const std::vector<uint16_t> path(path_text.begin(), path_text.end());
    const planb_search_root_options folder{sizeof(folder), PLANB_SEARCH_ROOT_FOLDER,
        path.data(), path.size(), nullptr, nullptr};
    const auto root = planb::search::root::open(engine, folder);
    if (root.partial())
        throw std::runtime_error("Incomplete example fixture");
    constexpr uint16_t term[] = {'q', 'u', 'a', 'r', 't', 'e', 'r', 'l', 'y'};
    const planb_search_query_options filename{sizeof(filename), PLANB_SEARCH_QUERY_IGNORE_CASE, term,
        interpreted ? size_t{0} : std::size(term), nullptr, 0};
    const planb_search_hybrid_source source{root.get(), nullptr};
    const planb_search_hybrid_options query_options{sizeof(query_options), 16, 8, 0,
        1, &source, 1, &filename, nullptr};
    planb_search_hybrid_query* raw_query = nullptr;
    check(planb_search_hybrid_open_predicates(&query_options, predicates.get(), nullptr, &raw_query));
    const Query query(raw_query, planb_search_hybrid_release);

    std::vector<std::u16string> paths;
    for (;;) {
        planb_search_hybrid_event* raw_event = nullptr;
        check(planb_search_hybrid_next(query.get(), 5000, &raw_event));
        if (!raw_event)
            throw std::runtime_error("Missing final event");
        const Event event(raw_event, planb_search_hybrid_event_release);
        planb_search_hybrid_event_info info{};
        info.size = sizeof(info);
        check(planb_search_hybrid_event_get(event.get(), &info));
        if (info.type == PLANB_SEARCH_HYBRID_ERROR)
            check(info.status);
        if (info.type == PLANB_SEARCH_HYBRID_INSERT) {
            std::u16string relative(info.path, info.path + info.path_units);
            std::replace(relative.begin(), relative.end(), u'\\', u'/');
            paths.push_back(relative);
        }
        if (info.type == PLANB_SEARCH_HYBRID_FINAL) {
            if (info.filename_health.state != PLANB_SEARCH_HYBRID_COMPLETE)
                throw std::runtime_error("Filename provider did not complete");
            break;
        }
    }
    std::sort(paths.begin(), paths.end());
    const std::vector<std::u16string> expected_paths = interpreted
        ? std::vector<std::u16string>{u"Reports/quarterly.pdf"}
        : std::vector<std::u16string>{u"Drafts/quarterly.pdf", u"Reports/quarterly.pdf", u"Reports/quarterly.txt"};
    if (paths != expected_paths)
        throw std::runtime_error("Unexpected example results");
    for (const auto& hit : paths)
        std::cout << fs::path(hit).generic_string() << '\n';
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
        if (argc == 2) {
            exercise(argv[1], literal(), false);
            return 0;
        }
#ifdef PLANB_EXAMPLE_BOTPSY
        if (argc == 3) {
            exercise(argv[1], propose(argv[2]), true);
            return 0;
        }
#endif
        std::cerr << "Usage: planb_example_filters <watched fixture> [verified BotPsy GGUF]\n";
        return 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
