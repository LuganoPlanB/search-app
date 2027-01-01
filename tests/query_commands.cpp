// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <planb/commands.h>
#include <planb/predicates.h>

#include <array>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
using namespace std::string_view_literals;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

using Parser = std::unique_ptr<planb_llm_query_parser, decltype(&planb_llm_query_parser_destroy)>;
using Proposal = std::unique_ptr<planb_llm_query_proposal, decltype(&planb_llm_query_proposal_destroy)>;
using Prepared = std::unique_ptr<planb_search_predicates, decltype(&planb_search_predicates_release)>;
using Cancel = std::unique_ptr<planb_llm_cancel, decltype(&planb_llm_cancel_destroy)>;

planb_llm_utf8 view(std::string_view text) { return {text.data(), text.size()}; }

planb_llm_query_options request(std::string_view text, std::string_view locale, uint32_t timeout = 0,
                                std::string_view zone = "UTC") {
    return {sizeof(planb_llm_query_options), view(text), view(locale), view("2026-03-01"), view(zone), timeout};
}

Proposal propose(const Parser& parser, const planb_llm_query_options& options) {
    planb_llm_query_proposal* raw = nullptr;
    const auto status = planb_llm_query_propose(parser.get(), &options, nullptr, &raw);
    if (status != PLANB_LLM_OK)
        throw std::runtime_error(planb_llm_status_string(status));
    CHECK(raw);
    return Proposal(raw, planb_llm_query_proposal_destroy);
}

planb_llm_query_view inspect(const Proposal& result, std::string_view original) {
    planb_llm_query_view out{};
    out.size = sizeof(out);
    CHECK(planb_llm_query_proposal_view(result.get(), &out) == PLANB_LLM_OK);
    CHECK(std::string_view(out.original_literal.data, out.original_literal.bytes) == original);
    return out;
}

void round_trip(const planb_llm_query_view& proposal, std::string_view expected) {
    std::array<planb_search_predicate, PLANB_SEARCH_PREDICATE_MAX> conditions{};
    CHECK(proposal.count <= conditions.size());
    for (size_t i = 0; i < proposal.count; ++i) {
        const auto& item = proposal.conditions[i];
        conditions[i] = {{item.field.data, item.field.bytes}, {item.value.data, item.value.bytes}};
    }
    const auto original = proposal.original_literal;
    const planb_search_predicate_options input{sizeof(input), PLANB_SEARCH_PREDICATE_PROPOSED,
        PLANB_SEARCH_DATE_ISO, 0, conditions.data(), proposal.count, {original.data, original.bytes}};
    planb_search_predicates* raw = nullptr;
    CHECK(planb_search_predicates_prepare(&input, &raw).code == PLANB_SEARCH_OK && raw);
    Prepared prepared(raw, planb_search_predicates_release);
    planb_search_predicate_preview preview{};
    preview.size = sizeof(preview);
    CHECK(planb_search_predicates_preview(prepared.get(), &preview).code == PLANB_SEARCH_OK);
    const auto disposition = proposal.count ? PLANB_SEARCH_PREDICATE_READY : PLANB_SEARCH_PREDICATE_LITERAL_FALLBACK;
    CHECK(preview.disposition == disposition);
    CHECK(std::string_view(preview.interpreted.data, preview.interpreted.bytes) == expected);
}

void no_conditions(const Parser& parser, std::string_view text, std::string_view locale, uint32_t disposition,
                   uint32_t reason, uint32_t timeout = 0, std::string_view zone = "UTC") {
    const auto result = propose(parser, request(text, locale, timeout, zone));
    const auto out = inspect(result, text);
    CHECK(out.disposition == disposition && out.reason == reason && !out.count && !out.conditions);
    if (disposition == PLANB_LLM_QUERY_LITERAL_FALLBACK)
        round_trip(out, text);
}

void fallback() {
    const Parser disabled(nullptr, planb_llm_query_parser_destroy);
    const auto text = "Find PDF files under \"Données Exactes\" except drafts"sv;
    no_conditions(disabled, text, "en-US", PLANB_LLM_QUERY_LITERAL_FALLBACK, PLANB_LLM_QUERY_UNAVAILABLE);

    auto invalid = request(text, "en-US");
    planb_llm_query_proposal* result = nullptr;
    invalid.reference_date = view("2026-02-29");
    CHECK(planb_llm_query_propose(nullptr, &invalid, nullptr, &result) == PLANB_LLM_INVALID_ARGUMENT && !result);
    invalid = request(text, "en-US", 0, "+15:00");
    CHECK(planb_llm_query_propose(nullptr, &invalid, nullptr, &result) == PLANB_LLM_INVALID_ARGUMENT && !result);
    const std::string oversized(PLANB_LLM_QUERY_MAX_BYTES + 1, 'a');
    invalid = request(oversized, "en-US");
    CHECK(planb_llm_query_propose(nullptr, &invalid, nullptr, &result) == PLANB_LLM_INVALID_ARGUMENT && !result);
    invalid = request("x\0y"sv, "en-US");
    CHECK(planb_llm_query_propose(nullptr, &invalid, nullptr, &result) == PLANB_LLM_INVALID_ARGUMENT && !result);
    invalid = request("\xc0\xbf"sv, "en-US");
    CHECK(planb_llm_query_propose(nullptr, &invalid, nullptr, &result) == PLANB_LLM_INVALID_ARGUMENT && !result);
    invalid = request(text, "en-US");
    planb_llm_cancel* raw = nullptr;
    CHECK(planb_llm_cancel_create(&raw) == PLANB_LLM_OK);
    const Cancel stop(raw, planb_llm_cancel_destroy);
    planb_llm_cancel_request(stop.get());
    CHECK(planb_llm_query_propose(nullptr, &invalid, stop.get(), &result) == PLANB_LLM_CANCELLED && !result);
}

struct Gold {
    std::string_view text, locale, expected;
};

constexpr Gold gold[] = {
    {"Find PDF files under \"Archive/Annual Reports\"", "en-US",
        "extension=PDF\nkind=file\nunder=Archive/Annual Reports\n"},
    {"Finde TXT-Dateien geändert seit gestern", "de-DE",
        "extension=TXT\nkind=file\nmodified_from=2026-02-28\n"},
    {"Trouve les fichiers PDF sous \"Archives/Été\"", "fr-FR",
        "extension=PDF\nkind=file\nunder=Archives/Été\n"},
    {"Trova i file .ods modificati fino al 28/02/2026", "it-IT",
        "extension=ods\nkind=file\nmodified_through=2026-02-28\n"},
};

void real_model(const char* model) {
    planb_llm_query_parser* raw = nullptr;
    CHECK(planb_llm_query_parser_open("relative.gguf", nullptr, &raw) == PLANB_LLM_INVALID_ARGUMENT && !raw);
    const auto status = planb_llm_query_parser_open(model, nullptr, &raw);
    if (status != PLANB_LLM_OK)
        throw std::runtime_error(planb_llm_status_string(status));
    const Parser parser(raw, planb_llm_query_parser_destroy);
    planb_llm_provider_info info{};
    CHECK(planb_llm_query_parser_info(parser.get(), &info) == PLANB_LLM_OK);
    CHECK(info.provider == "llama.cpp CPU GGUF"sv);
    CHECK(info.model_revision == "17bb36aa29c58fcde8e321aaaad3f2f7372aa655"sv);
    CHECK(info.runtime_version == "3ed7284f2d9e22b2d1a7d05c1416c00c5a9f0bc7"sv);

    size_t passed = 0;
    for (const auto& entry : gold) {
        const auto result = propose(parser, request(entry.text, entry.locale, 60000));
        const auto out = inspect(result, entry.text);
        std::printf("gold %.*s disposition=%u reason=%u count=%zu\n", static_cast<int>(entry.locale.size()),
            entry.locale.data(), out.disposition, out.reason, out.count);
        if (out.disposition == PLANB_LLM_QUERY_READY && out.reason == PLANB_LLM_QUERY_INTERPRETED) {
            round_trip(out, entry.expected);
            ++passed;
        }
    }
    CHECK(passed == std::size(gold));
    for (const auto text : {"Find PDF files except drafts", "Find PDF files over 300 credits", "Find sensitive files",
             "Find PDF files tagged sapphire", "Find PDF files modified since 03/04/2026",
             "Rename the pretend item to Summer Notes", "Find PDF files under \"Drafts\" and count them",
             "Find PDF files under \"../Drafts\""})
        no_conditions(parser, text, "en-US", PLANB_LLM_QUERY_CLARIFY, PLANB_LLM_QUERY_UNSUPPORTED);
    no_conditions(parser, "Find PDF files modified since today", "en-US", PLANB_LLM_QUERY_CLARIFY,
        PLANB_LLM_QUERY_UNSUPPORTED, 0, "+01:00");
    no_conditions(parser, "Find PDF files", "pt-BR", PLANB_LLM_QUERY_CLARIFY, PLANB_LLM_QUERY_UNSUPPORTED);
    no_conditions(parser, "Find PDF files", "en-US", PLANB_LLM_QUERY_LITERAL_FALLBACK, PLANB_LLM_QUERY_TIMEOUT, 1);
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1)
            fallback();
        else if (argc == 2)
            real_model(argv[1]);
        else
            return 2;
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
