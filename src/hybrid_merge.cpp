// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "hybrid_merge.hpp"

#include <algorithm>
#include <string_view>
#include <utility>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace planb::hybrid {
namespace {

uint64_t score(const Row &row) {
    // Fixed-point reciprocal rank fusion. The integer representation gives
    // identical comparisons on each target.
    const auto weight = [](uint32_t rank) {
        return rank ? UINT64_C(1000000000) / (UINT64_C(60) + rank) : 0;
    };
    return weight(row.filename_rank) + weight(row.content_rank) + weight(row.semantic_rank);
}

} // namespace

bool literal_filename_query(uint32_t flags) noexcept {
    return !(flags & (PLANB_SEARCH_QUERY_FULL_PATH | PLANB_SEARCH_QUERY_WILDCARD |
                      PLANB_SEARCH_QUERY_REGEX));
}

bool exact_filename_match(std::u16string_view name, std::u16string_view term, uint32_t flags) {
    if (!literal_filename_query(flags) || name.size() != term.size())
        return false;
    if (!(flags & PLANB_SEARCH_QUERY_IGNORE_CASE) || name.empty())
        return name == term;
#ifdef _WIN32
    return CompareStringOrdinal(reinterpret_cast<const wchar_t *>(name.data()),
        static_cast<int>(name.size()), reinterpret_cast<const wchar_t *>(term.data()),
        static_cast<int>(term.size()), TRUE) == CSTR_EQUAL;
#else
    const auto fold = [](char16_t ch) {
        return ch >= u'A' && ch <= u'Z' ? ch + (u'a' - u'A') : ch;
    };
    return std::equal(name.begin(), name.end(), term.begin(),
        [&](char16_t a, char16_t b) { return fold(a) == fold(b); });
#endif
}

Merger::Merger(std::u16string term, uint32_t flags)
    : term_(std::move(term)), filename_flags_(flags) {}

std::optional<Merger::Update> Merger::offer(Hit hit, const OccurrenceAccess &access) {
    const auto generation = root_generations_.try_emplace(
        hit.occurrence.root_id, hit.occurrence.generation).first;
    if (generation->second != hit.occurrence.generation)
        return std::nullopt;

    HitKey key{hit.occurrence.absolute_path,
        hit.occurrence.cross_root_identity.value_or(hit.occurrence.identity), {}};
    // Both adapters already resolved the outer source to this physical
    // occurrence. The member path identifies a nested row within that source.
    // Keep the Recoll URL in its metadata for callers.
    if (hit.content && !hit.content->ipath.empty()) {
        key.member_path = hit.content->ipath;
    } else if (hit.semantic && !hit.semantic->member.empty()) {
        key.member_path = hit.semantic->member;
    }
    auto [row, inserted] = rows_.try_emplace(std::move(key), next_anchor_,
        std::move(hit.occurrence), std::move(hit.basename), hit.kind);
    if (inserted)
        ++next_anchor_;

    auto &value = row->second;
    bool changed = inserted;
    if (!inserted && hit.occurrence.root_id != value.occurrence.root_id &&
        (hit.occurrence.root_id < value.occurrence.root_id ||
            (access && !access(value.occurrence, value.kind)))) {
        value.occurrence = std::move(hit.occurrence);
        changed = true;
    }
    if (value.semantic && value.semantic->current && !value.semantic->current()) {
        value.semantic.reset();
        value.semantic_rank = 0;
        changed = true;
    }

    if (hit.semantic) {
        if (!value.semantic_rank || hit.rank < value.semantic_rank) {
            value.semantic_rank = hit.rank;
            value.semantic = std::move(hit.semantic);
            changed = true;
        }
    } else if (hit.content) {
        if (!value.content || hit.rank < value.content_rank ||
            (hit.rank == value.content_rank && *hit.content < *value.content)) {
            value.content_rank = hit.rank;
            value.content = std::move(hit.content);
            changed = true;
        }
    } else if (!value.filename_rank || hit.rank < value.filename_rank) {
        value.filename_rank = hit.rank;
        value.exact_filename = exact_filename_match(value.basename, term_, filename_flags_);
        changed = true;
    }
    if (changed)
        return Update{&*row, inserted};
    return std::nullopt;
}

std::vector<const Merger::Entry *> Merger::ordered() const {
    std::vector<const Entry *> result;
    result.reserve(rows_.size());
    for (const auto &row : rows_)
        result.push_back(&row);
    std::sort(result.begin(), result.end(), [](const Entry *a, const Entry *b) {
        if (a->second.exact_filename != b->second.exact_filename)
            return a->second.exact_filename;
        const auto first = score(a->second);
        const auto second = score(b->second);
        return first != second ? first > second : a->first < b->first;
    });
    return result;
}

} // namespace planb::hybrid
