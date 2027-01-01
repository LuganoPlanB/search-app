// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "hybrid_merge.hpp"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <tuple>
#include <utility>

namespace {

using namespace planb::hybrid;

void require(bool condition, const char *description) {
    if (!condition) {
        std::cerr << description << '\n';
        std::exit(1);
    }
}

Hit name(Occurrence path, std::u16string basename, uint32_t rank) {
    return {std::move(path), std::move(basename), PLANB_SEARCH_KIND_FILE, rank, std::nullopt};
}

Hit text(Hit hit, uint32_t rank, std::string url, std::string member = {}, std::string passage = {}) {
    hit.rank = rank;
    hit.content = ContentMatch{std::move(url), std::move(member), "text/plain", {}, {},
        std::move(passage)};
    return hit;
}

using Result = std::tuple<HitKey, uint32_t, uint32_t, uint32_t, bool,
    std::optional<ContentMatch>, Occurrence>;

std::vector<Result> replay(const std::vector<Hit> &hits) {
    Merger merger(u"report.txt", 0);
    for (const auto &hit : hits)
        static_cast<void>(merger.offer(hit));
    std::vector<Result> result;
    for (const auto *entry : merger.ordered()) {
        const auto &[key, row] = *entry;
        result.emplace_back(key, row.sources(), row.filename_rank, row.content_rank,
            row.exact_filename, row.content, row.occurrence);
    }
    return result;
}

void replay_occurrences() {
    const SourceIdentity shared_file{42, 16, 0};
    const auto physical = name({3, 5, u"alpha/report.txt", shared_file, u"/root/alpha/report.txt"},
        u"report.txt", 8);
    const auto overlap = name({2, 1, u"report.txt", shared_file, u"/root/alpha/report.txt"},
        u"report.txt", 12);
    const auto hard_link = name({3, 5, u"beta/report.txt", shared_file, u"/root/beta/report.txt"},
        u"report.txt", 9);
    const auto other_root = name({4, 5, u"report.txt", shared_file, u"/unrelated/report.txt"},
        u"report.txt", 10);
    const auto another_file = name({3, 5, u"gamma/report.txt", {42, 99, 0}, u"/root/gamma/report.txt"},
        u"report.txt", 11);
    const auto prefix = name({3, 5, u"alpha/new-report.txt", {42, 30, 0}, u"/root/alpha/new-report.txt"},
        u"new-report.txt", 1);
    const auto nested1 = text(physical, 2, "file:///alpha/report.txt", "archive:1/mail:2");
    const auto nested2 = text(physical, 3, "file:///alpha/report.txt", "archive:1/mail:3");
    const auto nested3 = text(hard_link, 4, "file:///beta/report.txt", "archive:1/mail:2");
    const auto top = text(physical, 5, "file:///alpha/report.txt", {}, "first");
    const auto weaker = text(physical, 10, "file:///alpha/report.txt", {}, "later");
    const auto rank_tie = text(physical, 5, "file:///alpha/report.txt", {}, "second");
    const auto prefix_text = text(prefix, 1, "file:///alpha/new-report.txt");
    std::vector hits{physical, hard_link, another_file, nested1, nested2, nested3, weaker,
        top, prefix, prefix_text, rank_tie, overlap, other_root, hard_link, nested1, top};
    const auto result = replay(hits);
    require(result.size() == 8, "separate aliases and members with overlapping occurrences fused");
    require(std::get<0>(result.front()).absolute_path == physical.occurrence.absolute_path &&
        std::get<1>(result.front()) == (filename_source | content_source) &&
        std::get<5>(result.front())->passage == "first" &&
        std::get<6>(result.front()) == overlap.occurrence,
        "one enriched row for the physical occurrence with deterministic root provenance");
    require(std::get<0>(result[4]).absolute_path == prefix.occurrence.absolute_path,
        "exact basename beats a better fused rank; fusion beats member-only rank");

    std::reverse(hits.begin(), hits.end());
    require(replay(hits) == result, "reversed deliveries produce the same result");
    for (size_t batch = 1; batch < hits.size(); ++batch) {
        std::rotate(hits.begin(), hits.begin() + 1, hits.end());
        require(replay(hits) == result, "reordered partial deliveries produce the same result");
    }

    Merger progressive(u"report.txt", 0);
    const auto first = progressive.offer(top);
    require(first && first->inserted, "content-first insert");
    const auto anchor = first->entry->second.anchor;
    require(!progressive.offer(weaker), "worse duplicate ignored");
    const auto enriched = progressive.offer(physical);
    require(enriched && !enriched->inserted && enriched->entry == first->entry &&
        enriched->entry->second.anchor == anchor, "enrichment retains the first anchor");
    require(!progressive.offer(top), "identical duplicate ignored");
    const auto overlap_update = progressive.offer(overlap);
    require(overlap_update && !overlap_update->inserted && overlap_update->entry == first->entry &&
        overlap_update->entry->second.occurrence == overlap.occurrence &&
        overlap_update->entry->second.anchor == anchor, "overlap changes provenance in place");
    auto other_generation = physical;
    ++other_generation.occurrence.generation;
    other_generation.rank = 1;
    require(!progressive.offer(other_generation) &&
        progressive.ordered().front()->second.filename_rank == physical.rank,
        "another generation of a pinned root cannot enter the query");
}

void member_url_spelling() {
    const SourceIdentity archive{42, 16, 0};
    const auto first_root = name({7, 1, u"book.zip", archive, u"C:\\Selected\\book one.zip"},
        u"book one.zip", 1);
    auto other_root = name({3, 5, u"Selected\\book one.zip", archive, u"C:\\Selected\\book one.zip"},
        u"book one.zip", 2);
    other_root.semantic = SemanticMatch{"C:\\Selected\\book one.zip", "entry/a.txt", "revision",
        "semantic bytes"};
    Merger merger({}, 0);
    const auto physical = merger.offer(first_root);
    const auto lexical = merger.offer(text(first_root, 2, "file:///C:/Selected/book%20one.zip",
        "entry/a.txt", "lexical bytes"));
    const auto semantic = merger.offer(other_root);
    require(physical && lexical && semantic && semantic->entry == lexical->entry && !semantic->inserted,
        "resolved Recoll and semantic member share an anchor despite URL spelling");
    const auto &row = semantic->entry->second;
    require(row.sources() == (content_source | semantic_source) && row.occurrence == other_root.occurrence &&
        row.content->url == "file:///C:/Selected/book%20one.zip" && row.semantic->passage == "semantic bytes",
        "merged row retains both source passages and deterministic provenance");
    const auto alias = merger.offer(text(first_root, 1, "file://C:/Selected/book one.zip", "entry/a.txt"));
    require(alias && alias->entry == lexical->entry, "unescaped drive URI resolves to the same member");
    other_root.semantic->member = "entry/b.txt";
    const auto different = merger.offer(other_root);
    require(different && different->inserted && merger.ordered().size() == 3,
        "outer physical occurrence and distinct member remain separate");
}

void exact_mode() {
    const auto exact = name({1, 0, u"Report.txt", {}, u"/root/Report.txt"}, u"Report.txt", 400);
    const auto more = name({1, 0, u"Other-Report.txt", {}, u"/root/Other-Report.txt"}, u"Other-Report.txt", 1);
    for (const auto flags : {0u, PLANB_SEARCH_QUERY_IGNORE_CASE,
        PLANB_SEARCH_QUERY_IGNORE_CASE | PLANB_SEARCH_QUERY_WILDCARD,
        PLANB_SEARCH_QUERY_IGNORE_CASE | PLANB_SEARCH_QUERY_REGEX,
        PLANB_SEARCH_QUERY_IGNORE_CASE | PLANB_SEARCH_QUERY_FULL_PATH}) {
        Merger merger(u"report.txt", flags);
        const auto first = merger.offer(exact);
        const auto second = merger.offer(more);
        const bool protected_name = flags == PLANB_SEARCH_QUERY_IGNORE_CASE;
        require(first->entry->second.exact_filename == protected_name &&
            merger.ordered().front() == (protected_name ? first->entry : second->entry),
            "whole-basename priority follows the literal and case policies");
    }
}

} // namespace

int main() {
    replay_occurrences();
    member_url_spelling();
    exact_mode();
}
