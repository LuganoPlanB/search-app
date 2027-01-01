// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "predicates.hpp"

#include "content.hpp"
#include "recoll_response.hpp"
#include "utf8.hpp"

#include <charconv>
#include <chrono>
#include <stdexcept>

namespace planb::hybrid {

std::u16string predicate_utf16(std::string_view text) {
    std::u16string result;
    for (size_t offset = 0; offset < text.size();) {
        uint32_t point = 0;
        if (!planb::text::utf8_next(text, offset, point))
            throw std::invalid_argument("Invalid UTF-8 predicate");
        if (point <= 0xffff)
            result.push_back(static_cast<char16_t>(point));
        else {
            point -= 0x10000;
            result.push_back(static_cast<char16_t>(0xd800 + (point >> 10)));
            result.push_back(static_cast<char16_t>(0xdc00 + (point & 0x3ff)));
        }
    }
    return result;
}

} // namespace planb::hybrid

namespace {
using planb::content::status;
using planb::hybrid::predicate_utf16;
using namespace std::chrono;

bool read(planb_search_utf8_view input, std::string_view &out, size_t max) {
    if ((!input.data && input.bytes) || input.bytes > max)
        return false;
    out = input.bytes ? std::string_view(input.data, input.bytes) : std::string_view{};
    return out.empty() || planb::content::valid_utf8(out);
}

std::optional<int> digits(std::string_view part) {
    if (part.empty() || part.find_first_not_of("0123456789") != std::string_view::npos)
        return {};
    int number = 0;
    const auto converted = std::from_chars(part.data(), part.data() + part.size(), number);
    if (converted.ec != std::errc{})
        return {};
    return number;
}

std::optional<int64_t> parse_date(std::string_view input, uint32_t order, std::string &iso) {
    if (input.size() != 10)
        return {};
    if (input[4] == '-' && input[7] == '-') {
        iso.assign(input);
    } else if (order != PLANB_SEARCH_DATE_ISO && input[2] == '/' && input[5] == '/') {
        const auto day = order == PLANB_SEARCH_DATE_DMY ? 0 : 3;
        const auto month = order == PLANB_SEARCH_DATE_DMY ? 3 : 0;
        iso = std::string(input.substr(6, 4)) + "-" + std::string(input.substr(month, 2)) +
            "-" + std::string(input.substr(day, 2));
    } else {
        return {};
    }
    const auto y = digits(std::string_view(iso).substr(0, 4));
    const auto m = digits(std::string_view(iso).substr(5, 2));
    const auto d = digits(std::string_view(iso).substr(8, 2));
    if (!y || !m || !d || *y < 1)
        return {};
    const year_month_day date{year(*y), month(static_cast<unsigned>(*m)), day(static_cast<unsigned>(*d))};
    if (!date.ok())
        return {};
    return sys_days(date).time_since_epoch().count();
}

bool relative_path(std::string_view text) {
    if (text.empty() || text.back() == '/' || text.find_first_of("\\:\"<>|?*") != std::string_view::npos)
        return false;
    while (!text.empty()) {
        const auto slash = text.find('/');
        const auto part = text.substr(0, slash);
        if (part.empty() || part == "." || part == ".." ||
            part.find_first_of("\r\n\t") != std::string_view::npos || part.back() == ' ' || part.back() == '.')
            return false;
        if (slash == std::string_view::npos)
            return true;
        text.remove_prefix(slash + 1);
    }
    return true;
}

uint32_t parse_condition(std::string_view field, std::string_view value, uint32_t order,
    planb::hybrid::PredicateFilters &filters, std::string &canonical) {
    if (value.empty())
        return PLANB_SEARCH_PREDICATE_MISSING;
    canonical.assign(value);
    if (field == "extension") {
        if (value.size() > 64 || value.find_first_not_of(
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") != std::string_view::npos)
            return PLANB_SEARCH_PREDICATE_INVALID;
        auto extension = predicate_utf16(value);
        if (!filters.extension.empty() && filters.extension != extension)
            return PLANB_SEARCH_PREDICATE_CONFLICT;
        filters.extension = std::move(extension);
    } else if (field == "kind") {
        const uint32_t kind = value == "file" ? PLANB_SEARCH_KIND_FILE :
            value == "directory" ? PLANB_SEARCH_KIND_DIRECTORY : 0;
        if (!kind)
            return PLANB_SEARCH_PREDICATE_INVALID;
        if (filters.kind && filters.kind != kind)
            return PLANB_SEARCH_PREDICATE_CONFLICT;
        filters.kind = kind;
    } else if (field == "under") {
        if (!relative_path(value))
            return PLANB_SEARCH_PREDICATE_INVALID;
        auto under = predicate_utf16(value);
        if (!filters.under.empty() && filters.under != under)
            return PLANB_SEARCH_PREDICATE_CONFLICT;
        filters.under = std::move(under);
    } else if (field == "modified_from" || field == "modified_through") {
        const auto day = parse_date(value, order, canonical);
        if (!day)
            return PLANB_SEARCH_PREDICATE_INVALID;
        auto &bound = field == "modified_from" ? filters.from : filters.through;
        if (bound && bound != day)
            return PLANB_SEARCH_PREDICATE_CONFLICT;
        bound = day;
    } else {
        return PLANB_SEARCH_PREDICATE_UNKNOWN;
    }
    if ((!filters.extension.empty() && filters.kind == PLANB_SEARCH_KIND_DIRECTORY) ||
        (filters.from && filters.through && *filters.from > *filters.through))
        return PLANB_SEARCH_PREDICATE_CONFLICT;
    return 0;
}

} // namespace

planb_search_status planb_search_predicates_prepare(const planb_search_predicate_options *options,
    planb_search_predicates **out) {
    if (!out)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    *out = nullptr;
    planb_search_predicate_options input{};
    if (!planb::content::read_options(options, input) || input.reserved ||
        input.origin > PLANB_SEARCH_PREDICATE_PROPOSED || input.date_order > PLANB_SEARCH_DATE_MDY ||
        input.count > PLANB_SEARCH_PREDICATE_MAX || (input.count && !input.conditions))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    return planb::content::boundary([&] {
        std::string_view literal;
        if (!read(input.original_literal, literal, PLANB_SEARCH_CONTENT_TEXT_MAX))
            return status(PLANB_SEARCH_INVALID_ARGUMENT);
        auto prepared = std::make_unique<planb_search_predicates>();
        if (input.origin == PLANB_SEARCH_PREDICATE_PROPOSED && !input.count) {
            prepared->disposition = literal.empty() ? PLANB_SEARCH_PREDICATE_BLOCKED :
                PLANB_SEARCH_PREDICATE_LITERAL_FALLBACK;
            prepared->reason = PLANB_SEARCH_PREDICATE_MISSING;
            prepared->literal.assign(literal);
            prepared->interpreted = prepared->literal;
        }
        for (size_t i = 0; i < input.count; ++i) {
            std::string_view field, value;
            std::string canonical;
            const auto &condition = input.conditions[i];
            uint32_t reason = PLANB_SEARCH_PREDICATE_INVALID;
            if (read(condition.field, field, 64) && read(condition.value, value, 4096))
                reason = field.empty() ? PLANB_SEARCH_PREDICATE_MISSING :
                    parse_condition(field, value, input.date_order, prepared->filters, canonical);
            if (reason) {
                prepared->disposition = PLANB_SEARCH_PREDICATE_BLOCKED;
                prepared->reason = reason;
                prepared->condition = static_cast<uint32_t>(i);
                prepared->interpreted.clear();
                break;
            }
            prepared->interpreted.append(field).append("=").append(canonical).append("\n");
        }
        *out = prepared.release();
        return status(PLANB_SEARCH_OK);
    });
}

planb_search_status planb_search_predicates_preview(const planb_search_predicates *predicates,
    planb_search_predicate_preview *out) {
    if (!predicates || !out || out->size < sizeof(*out))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    const auto &text = predicates->interpreted;
    *out = {sizeof(*out), predicates->disposition, predicates->reason, predicates->condition,
        {text.data(), text.size()}};
    return status(PLANB_SEARCH_OK);
}

void planb_search_predicates_release(planb_search_predicates *predicates) { delete predicates; }
