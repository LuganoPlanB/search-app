// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <planb/commands.h>

#include "botpsy.hpp"
#include "llm_internal.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <memory>
#include <mutex>

namespace {
using namespace std::chrono;
using namespace std::string_view_literals;
using namespace planb::llm;

constexpr auto model_revision = "17bb36aa29c58fcde8e321aaaad3f2f7372aa655";
constexpr auto runtime_revision = "3ed7284f2d9e22b2d1a7d05c1416c00c5a9f0bc7";
constexpr auto weights_sha = "482db2dfdbc8ab7db3d3216fd8ef071d7381dd8547aff9933bc03312839d4d83";

using Conditions = std::vector<std::pair<std::string_view, std::string>>;

struct Wording {
    std::string_view locale, files_prefix, files_suffix, path, since, through, today, yesterday;
    bool month_first;
};

constexpr Wording wording[] = {
    {"en-US", "Find ", " files", " under ", " modified since ", " modified through ", "today", "yesterday", true},
    {"de-DE", "Finde ", "-Dateien", " unter ", " geändert seit ", " geändert bis ", "heute", "gestern", false},
    {"fr-FR", "Trouve les fichiers ", "", " sous ", " modifiés depuis ", " modifiés jusqu'au ",
        "aujourd'hui", "hier", false},
    {"it-IT", "Trova i file ", "", " in ", " modificati dal ", " modificati fino al ", "oggi", "ieri", false},
};

bool extension_name(std::string_view text, bool explicit_dot) {
    if (text.empty() || text.size() > 16)
        return false;
    if (explicit_dot)
        return true;
    // Bare words otherwise turn phrases such as "Find sensitive files" into
    // an unintended extension filter.
    constexpr std::string_view common[] = {"csv", "doc", "docx", "gif", "html", "jpeg",
        "jpg", "md", "odt", "ods", "pdf", "png", "pptx", "rtf", "tsv", "txt", "xlsx", "zip"};
    std::string lower(text);
    for (char& c : lower) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c + 'a' - 'A');
    }
    return std::find(std::begin(common), std::end(common), lower) != std::end(common);
}

bool valid_text(std::string_view text) {
    for (size_t offset = 0; offset < text.size();) {
        uint32_t point = 0;
        if (!planb::text::utf8_next(text, offset, point) || point < 32 || (point >= 127 && point < 160))
            return false;
    }
    return true;
}

std::string_view read_text(planb_llm_utf8 text, size_t max) {
    if (!text.data || !text.bytes || text.bytes > max)
        throw InferenceError(PLANB_LLM_INVALID_ARGUMENT);
    auto value = detail::utf8_view(text);
    if (!valid_text(value))
        throw InferenceError(PLANB_LLM_INVALID_ARGUMENT);
    return value;
}

std::optional<unsigned> digits(std::string_view text) {
    unsigned value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
        return {};
    return value;
}

std::optional<sys_days> parse_day(std::string_view text, bool localized = false, bool month_first = false) {
    if (text.size() != 10)
        return {};
    std::optional<unsigned> y, m, d;
    if (text[4] == '-' && text[7] == '-') {
        y = digits(text.substr(0, 4));
        m = digits(text.substr(5, 2));
        d = digits(text.substr(8, 2));
    } else if (localized && text[2] == '/' && text[5] == '/') {
        y = digits(text.substr(6, 4));
        m = digits(text.substr(month_first ? 0 : 3, 2));
        d = digits(text.substr(month_first ? 3 : 0, 2));
        // Ask which date the caller meant when both orders are plausible.
        if (m && d && *m <= 12 && *d <= 12 && *m != *d)
            return {};
    }
    if (!y || !m || !d || *y == 0)
        return {};
    const year_month_day date{year(static_cast<int>(*y)), month(*m), std::chrono::day(*d)};
    return date.ok() ? std::optional(sys_days(date)) : std::nullopt;
}

std::string iso_date(sys_days date) {
    const year_month_day civil(date);
    if (civil.year() < year(1) || civil.year() > year(9999))
        return {};
    std::array<char, 11> buffer{};
    std::snprintf(buffer.data(), buffer.size(), "%04d-%02u-%02u", int(civil.year()),
        unsigned(civil.month()), unsigned(civil.day()));
    return buffer.data();
}

bool valid_zone(std::string_view zone) {
    if (zone == "UTC")
        return true;
    if (zone.size() != 6 || (zone[0] != '+' && zone[0] != '-') || zone[3] != ':')
        return false;
    const auto hours = digits(zone.substr(1, 2)), minutes = digits(zone.substr(4, 2));
    return hours && minutes && *minutes < 60 && (*hours < 14 || (*hours == 14 && *minutes == 0));
}

bool strip(std::string_view& text, std::string_view prefix) {
    if (!text.starts_with(prefix))
        return false;
    text.remove_prefix(prefix.size());
    return true;
}

bool path_text(std::string_view path) {
    if (path.empty() || path.size() > 128 || path.back() == '/' ||
        path.find_first_of("\\:\"<>|?*") != std::string_view::npos)
        return false;
    while (!path.empty()) {
        const auto slash = path.find('/');
        const auto segment = path.substr(0, slash);
        if (segment.empty() || segment.back() == '.' || segment.back() == ' ')
            return false;
        if (slash == std::string_view::npos)
            return true;
        path.remove_prefix(slash + 1);
    }
    return false;
}

// Account for every character of the request before allowing a positive
// interpretation. The predicate ABI cannot encode exclusions, amounts or
// arbitrary text conditions, so a partially understood request stays literal
// or asks for clarification as a whole.
Conditions supported_conditions(std::string_view text, const Wording& terms,
                                sys_days reference, bool utc) {
    if (!strip(text, terms.files_prefix))
        return {};
    const bool dotted = strip(text, ".");
    const auto end = text.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789");
    const auto extension = text.substr(0, end);
    if (!extension_name(extension, dotted))
        return {};
    text.remove_prefix(extension.size());
    if (!strip(text, terms.files_suffix))
        return {};
    Conditions result{{"extension", std::string(extension)}, {"kind", "file"}};
    if (strip(text, terms.path)) {
        if (!strip(text, "\""))
            return {};
        const auto close = text.find('"');
        if (close == text.npos || !path_text(text.substr(0, close)))
            return {};
        result.emplace_back("under", text.substr(0, close));
        text.remove_prefix(close + 1);
    }
    if (text.empty())
        return result;
    const bool lower = strip(text, terms.since);
    if ((!lower && !strip(text, terms.through)) || !utc)
        return {};
    const auto date = text == terms.today ? std::optional(reference) :
        text == terms.yesterday ? std::optional(reference - days(1)) : parse_day(text, true, terms.month_first);
    const auto value = date ? iso_date(*date) : std::string{};
    if (value.empty())
        return {};
    result.emplace_back(lower ? "modified_from" : "modified_through", value);
    return result;
}

planb_llm_utf8 view(std::string_view value) noexcept { return {value.data(), value.size()}; }

#ifdef PLANB_LLM_BOTPSY
const ModelManifest& botpsy_manifest() {
    static const ModelManifest manifest{
        "qvac/BotPsy-0.8B-GGUFs", model_revision, {{"botpsy-0.8b-q4_k_m-imat.gguf", 529296960, weights_sha}},
        "BotPsy by Tether Data, S.A. de C.V. Apache 2.0. See the pinned model repository's LICENSE "
        "and ATTRIBUTIONS.md at https://huggingface.co/qvac/BotPsy-0.8B-GGUFs."};
    return manifest;
}

std::string proposal_json(const Conditions& conditions) {
    std::string result = "{\"conditions\":[";
    for (const auto& [field, value] : conditions) {
        if (result.back() != '[')
            result += ',';
        result.append("{\"field\":\"").append(field).append("\",\"value\":\"").append(value).append("\"}");
    }
    return result + "]}";
}
#endif

} // namespace

struct planb_llm_query_parser {
#ifdef PLANB_LLM_BOTPSY
    explicit planb_llm_query_parser(const std::filesystem::path& path, std::stop_token stop) : model(path, stop) {}
    detail::BotPsy model;
    mutable std::mutex inference;
#endif
};

struct planb_llm_query_proposal {
    std::string original;
    Conditions values;
    std::array<planb_llm_query_condition, 4> conditions{};
    uint32_t disposition = PLANB_LLM_QUERY_CLARIFY;
    uint32_t reason = PLANB_LLM_QUERY_UNSUPPORTED;

    void fallback(uint32_t cause) {
        disposition = PLANB_LLM_QUERY_LITERAL_FALLBACK;
        reason = cause;
    }
};

planb_llm_status planb_llm_query_parser_open(const char* model_path, const planb_llm_cancel* cancel,
                                           planb_llm_query_parser** result) {
    if (!result)
        return PLANB_LLM_INVALID_ARGUMENT;
    *result = nullptr;
    const auto stop = detail::stop_token(cancel);
    if (stop.stop_requested())
        return PLANB_LLM_CANCELLED;
#ifdef PLANB_LLM_BOTPSY
    return detail::inference_status([&] {
        std::filesystem::path path;
        if (model_path) {
            std::string_view value(model_path);
            if (value.empty() || !valid_text(value))
                throw InferenceError(PLANB_LLM_INVALID_ARGUMENT);
            path = std::filesystem::u8path(value);
            if (!path.is_absolute())
                throw InferenceError(PLANB_LLM_INVALID_ARGUMENT);
        }
        const auto model = resolve_model(botpsy_manifest(), model_storage(), path, stop);
        auto parser = std::make_unique<planb_llm_query_parser>(model.files.front(), stop);
        *result = parser.release();
    });
#else
    (void)model_path;
    return PLANB_LLM_PROVIDER_UNAVAILABLE;
#endif
}

void planb_llm_query_parser_destroy(planb_llm_query_parser* parser) { delete parser; }

planb_llm_status planb_llm_query_parser_info(const planb_llm_query_parser* parser,
                                           planb_llm_provider_info* result) {
    if (!parser || !result)
        return PLANB_LLM_INVALID_ARGUMENT;
    *result = {"llama.cpp CPU GGUF", runtime_revision, model_revision,
        "botpsy-0.8b-q4_k_m-imat/filters-v1/482db2dfdbc8ab7db3d3216fd8ef071d7381dd8547aff9933bc03312839d4d83",
        detail::botpsy_context_tokens, 0};
    return PLANB_LLM_OK;
}

planb_llm_status planb_llm_query_propose(const planb_llm_query_parser* parser,
    const planb_llm_query_options* options, const planb_llm_cancel* cancel,
    planb_llm_query_proposal** result) {
    if (!result)
        return PLANB_LLM_INVALID_ARGUMENT;
    *result = nullptr;
    if (!options || options->size < sizeof(*options) || options->timeout_ms > 60000)
        return PLANB_LLM_INVALID_ARGUMENT;
    const auto stop = detail::stop_token(cancel);
    return detail::inference_status([&] {
        const auto deadline = steady_clock::now() + milliseconds(options->timeout_ms ? options->timeout_ms : 30000);
        const auto text = read_text(options->text, PLANB_LLM_QUERY_MAX_BYTES);
        const auto locale = read_text(options->locale, 16);
        const auto reference_text = read_text(options->reference_date, 10);
        const auto reference = parse_day(reference_text);
        const auto zone = read_text(options->timezone, 6);
        if (!reference || !valid_zone(zone))
            throw InferenceError(PLANB_LLM_INVALID_ARGUMENT);
        if (stop.stop_requested())
            throw InferenceError(PLANB_LLM_CANCELLED);
        auto proposal = std::make_unique<planb_llm_query_proposal>();
        proposal->original.assign(text);
        if (!parser)
            proposal->fallback(PLANB_LLM_QUERY_UNAVAILABLE);
#ifdef PLANB_LLM_BOTPSY
        else {
            const auto* terms = std::find_if(std::begin(wording), std::end(wording),
                [&](const Wording& entry) { return entry.locale == locale; });
            auto conditions = terms == std::end(wording) ? Conditions{} :
                supported_conditions(text, *terms, *reference, zone == "UTC" || zone == "+00:00");
            if (!conditions.empty()) {
                const auto expected = proposal_json(conditions);
                std::string prompt = "Locale ";
                prompt.append(locale).append("; reference date ").append(reference_text)
                    .append("; timezone ").append(zone).append(".\nSearch request: ").append(text);
                std::unique_lock lock(parser->inference, std::try_to_lock);
                if (!lock) {
                    proposal->fallback(PLANB_LLM_QUERY_BUSY);
                } else {
                    try {
                        const auto response = parser->model.propose(prompt, expected, deadline, stop);
                        if (steady_clock::now() >= deadline) {
                            proposal->fallback(PLANB_LLM_QUERY_TIMEOUT);
                        } else if (response == expected) {
                            proposal->values = std::move(conditions);
                            for (size_t i = 0; i < proposal->values.size(); ++i)
                                proposal->conditions[i] = {view(proposal->values[i].first), view(proposal->values[i].second)};
                            proposal->reason = PLANB_LLM_QUERY_INTERPRETED;
                            proposal->disposition = PLANB_LLM_QUERY_READY;
                        } else {
                            proposal->reason = PLANB_LLM_QUERY_UNCONFIRMED;
                        }
                    } catch (const InferenceError&) {
                        proposal->fallback(PLANB_LLM_QUERY_INFERENCE_FAILED);
                    }
                }
            }
        }
#endif
        if (stop.stop_requested())
            throw InferenceError(PLANB_LLM_CANCELLED);
        *result = proposal.release();
    });
}

planb_llm_status planb_llm_query_proposal_view(const planb_llm_query_proposal* proposal,
                                             planb_llm_query_view* result) {
    if (!proposal || !result || result->size < sizeof(*result))
        return PLANB_LLM_INVALID_ARGUMENT;
    const auto count = proposal->values.size();
    *result = {sizeof(*result), proposal->disposition, proposal->reason,
        count ? proposal->conditions.data() : nullptr, count, view(proposal->original)};
    return PLANB_LLM_OK;
}

void planb_llm_query_proposal_destroy(planb_llm_query_proposal* proposal) { delete proposal; }
