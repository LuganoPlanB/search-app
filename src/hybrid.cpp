// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "hybrid_sources.hpp"

#include "content.hpp"
#include "llm_internal.hpp"
#include "recoll_response.hpp"

#include <algorithm>
#include <utility>

namespace {

using planb::content::boundary;
using planb::content::read_options;
using planb::content::status;
using namespace planb::hybrid;

static_assert(sizeof(planb_search_hybrid_options) == PLANB_SEARCH_HYBRID_OPTIONS_V1_SIZE);
static_assert(sizeof(planb_search_hybrid_event_info) == PLANB_SEARCH_HYBRID_EVENT_INFO_V1_SIZE);
static_assert(filename_source == PLANB_SEARCH_HYBRID_FILENAME);
static_assert(content_source == PLANB_SEARCH_HYBRID_CONTENT);

struct Providers {
    std::vector<SourceRoot> roots;
    FilenameOptions filename;
    ContentOptions content;
    uint32_t limit;
    planb_search_hybrid_ai_options ai{};
    std::string ai_text;
    bool restrict_content = false;
    bool joint = false;
    bool typed_budget = false;
    PredicateFilters predicates;
};

bool read_filename(const planb_search_query_options *options, FilenameOptions &out) {
    planb_search_query_options input{};
    if (!read_options(options, input) ||
        input.text_units > FFSSW_QUERY_MAX_TERM_UNITS ||
        input.extension_units > FFSSW_QUERY_MAX_TERM_UNITS ||
        (input.text_units && !input.text) || (input.extension_units && !input.extension))
        return false;
    out.flags = input.flags;
    if (input.text_units)
        out.term.assign(input.text, input.text + input.text_units);
    if (input.extension_units)
        out.extension.assign(input.extension, input.extension + input.extension_units);
    return true;
}

bool read_content(const planb_search_content_query_options *options, uint32_t timeout,
    ContentOptions &out) {
    planb_search_content_query_options input{};
    if (!read_options(options, input) || !timeout || timeout > 300000 ||
        input.offset || input.limit || input.reserved || !input.text ||
        !input.text_bytes || input.text_bytes > PLANB_SEARCH_CONTENT_TEXT_MAX ||
        input.mode > PLANB_SEARCH_CONTENT_RECOLL_SYNTAX ||
        input.location_kind > PLANB_SEARCH_CONTENT_LOCATION_LINE ||
        !planb::content::valid_utf8({input.text, input.text_bytes}))
        return false;
    out = {input.mode, input.location_kind, timeout, {input.text, input.text_bytes}};
    return true;
}

planb_search_utf8_view view(const std::string &text) noexcept {
    return {text.c_str(), text.size()};
}

bool read_ai(const planb_search_hybrid_ai_options *ai, uint32_t limit, bool joint, Providers &out) {
    if (!ai)
        return true;
    if (!read_options(ai, out.ai) || out.ai.rerank_limit > PLANB_LLM_MAX_BATCH ||
        (out.ai.reranker && !out.ai.rerank_limit))
        return false;
    out.restrict_content = true;
    if (!out.ai.semantic && !out.ai.reranker)
        return true;
    const auto text = out.ai.text;
    if (!text.data || !text.bytes || text.bytes > PLANB_SEARCH_CONTENT_TEXT_MAX ||
        !planb::content::valid_utf8({text.data, text.bytes}))
        return false;
    // Legacy fusion remains available only to the fixture evaluator.
#if defined(PLANB_SEARCH_EVALUATE_UNQUALIFIED_AI)
    constexpr bool legacy_enabled = true;
#else
    constexpr bool legacy_enabled = false;
#endif
#if defined(PLANB_SEARCH_EVALUATE_UNQUALIFIED_AI) || defined(PLANB_SEARCH_ENABLE_QUALIFIED_JOINT)
    constexpr bool joint_enabled = true;
#else
    constexpr bool joint_enabled = false;
#endif
    out.joint = joint && joint_enabled && out.ai.semantic && out.ai.reranker &&
        limit == PLANB_SEARCH_HYBRID_JOINT_SOURCE_LIMIT && out.ai.rerank_limit == PLANB_SEARCH_HYBRID_JOINT_PAIRS;
    if (out.joint || (!joint && legacy_enabled)) {
        out.ai_text.assign(text.data, text.bytes);
    } else {
        out.ai.semantic = nullptr;
        out.ai.reranker = nullptr;
    }
    return true;
}

planb_search_status rerank(const Providers &providers, const std::vector<std::string> &passages,
    std::vector<float> &scores, Progressive::Writer &writer) {
    std::vector<planb_llm_utf8> input;
    input.reserve(passages.size());
    for (const auto &passage : passages) {
        // Content snippets may be absent or too large to score. L5 bounds each
        // row to at most the model's buffer limit.
        input.push_back({passage.data(), passage.size()});
    }
    scores.resize(input.size());
    planb_llm_cancel work;
    const std::stop_callback forward(planb::llm::detail::stop_token(providers.ai.cancel),
        [&] { planb_llm_cancel_request(&work); });
    const Progressive::Writer::Interrupt interrupt(writer,
        [](void *p) noexcept { planb_llm_cancel_request(static_cast<planb_llm_cancel *>(p)); }, &work);
    const auto score = planb_llm_rerank(providers.ai.reranker,
        {providers.ai_text.data(), providers.ai_text.size()}, input.data(), input.size(), &work,
        scores.data(), scores.size());
    if (score == PLANB_LLM_OK)
        return status(PLANB_SEARCH_OK);
    return status(score == PLANB_LLM_CANCELLED ? PLANB_SEARCH_CANCELLED : PLANB_SEARCH_IO_ERROR,
        PLANB_SEARCH_DOMAIN_LLM, score);
}

bool apply_predicates(const planb_search_predicates &prepared, bool has_content, Providers &providers) {
    providers.restrict_content = true;
    if (prepared.disposition == PLANB_SEARCH_PREDICATE_LITERAL_FALLBACK) {
        const auto text = predicate_utf16(prepared.literal);
        return literal_filename_query(providers.filename.flags) &&
            std::ranges::equal(providers.filename.term, text) &&
            (!has_content || (providers.content.mode == PLANB_SEARCH_CONTENT_LITERAL &&
                providers.content.term == prepared.literal));
    }

    providers.predicates = prepared.filters;
    const auto &filters = providers.predicates;
    auto &filename = providers.filename;
    if (!filters.extension.empty()) {
        if (!filename.extension.empty() && !std::ranges::equal(filename.extension, filters.extension))
            return false;
        filename.extension.assign(filters.extension.begin(), filters.extension.end());
    }
    if (filters.kind == PLANB_SEARCH_KIND_FILE)
        filename.flags |= PLANB_SEARCH_QUERY_FILES_ONLY;
    if (filters.kind == PLANB_SEARCH_KIND_DIRECTORY)
        filename.flags |= PLANB_SEARCH_QUERY_DIRECTORIES_ONLY;
    if (filename.flags & PLANB_SEARCH_QUERY_DIRECTORIES_ONLY)
        return !(filename.flags & PLANB_SEARCH_QUERY_FILES_ONLY) && filename.extension.empty();
    return true;
}

} // namespace

struct planb_search_hybrid_query {
    Progressive stream;
    planb_search_hybrid_query(const planb_search_hybrid_options &options, const FilenameOptions &name)
        : stream(options.query_id, options.queue_capacity,
            std::u16string(name.term.begin(), name.term.end()), name.flags) {}
};

namespace {

planb_search_status open_hybrid(const planb_search_hybrid_options *options,
    const planb_search_hybrid_ai_options *ai, bool joint, const planb_search_predicates *predicates,
    planb_search_hybrid_query **out) {
    if (!out)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    *out = nullptr;
    planb_search_hybrid_options input{};
    if (!read_options(options, input) || !input.query_id || !input.limit_per_source ||
        input.limit_per_source > PLANB_SEARCH_HYBRID_LIMIT_MAX || !input.queue_capacity ||
        input.queue_capacity > PLANB_SEARCH_HYBRID_QUEUE_MAX || !input.sources ||
        !input.source_count || input.source_count > PLANB_SEARCH_HYBRID_ROOTS_MAX ||
        (!input.content && input.content_timeout_ms) ||
        (predicates && predicates->disposition == PLANB_SEARCH_PREDICATE_BLOCKED))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    return boundary([&] {
        auto providers = std::make_shared<Providers>();
        const bool fallback = predicates && predicates->disposition == PLANB_SEARCH_PREDICATE_LITERAL_FALLBACK;
        if (!read_ai(fallback ? nullptr : ai, input.limit_per_source, joint, *providers) ||
            !read_filename(input.filename, providers->filename) ||
            (input.content && !read_content(input.content, input.content_timeout_ms, providers->content)))
            return status(PLANB_SEARCH_INVALID_ARGUMENT);
        if (predicates && !apply_predicates(*predicates, input.content != nullptr, *providers))
            return status(PLANB_SEARCH_INVALID_ARGUMENT);
        providers->typed_budget = predicates != nullptr;
        if (input.content && providers->content.mode == PLANB_SEARCH_CONTENT_RECOLL_SYNTAX) {
            // A raw Recoll expression may include restrictions the semantic
            // provider cannot interpret. Keep the approved deterministic query.
            providers->ai.semantic = nullptr;
            providers->ai.reranker = nullptr;
        }
        providers->limit = input.limit_per_source;
        bool content_enabled = false;
        for (size_t i = 0; i < input.source_count; ++i) {
            const auto &source = input.sources[i];
            if (!source.root || (source.content && !input.content))
                return status(PLANB_SEARCH_INVALID_ARGUMENT);
            RootSnapshot root{};
            if (const auto retained = retain_root(*source.root, root); retained.code != PLANB_SEARCH_OK)
                return retained;
            if (std::ranges::any_of(providers->roots, [&](const SourceRoot &prior) {
                    return prior.root.info.root_id == root.info.root_id;
                }))
                return status(PLANB_SEARCH_INVALID_ARGUMENT);
            content_enabled |= source.content != nullptr;
            providers->roots.push_back({std::move(root), source.content});
        }
        if (input.content && !content_enabled)
            return status(PLANB_SEARCH_INVALID_ARGUMENT);
        if (predicates || joint || ai) {
            // Validate the full effective filename options before any other
            // provider can reinterpret or bypass a malformed restriction.
            Cursor validation(nullptr, ffssw_query_release);
            const auto checked = open_cursor(providers->roots.front().root.index.get(),
                providers->filename.get(), validation);
            if (checked.code != PLANB_SEARCH_OK)
                return checked;
        }

        auto query = std::make_unique<planb_search_hybrid_query>(input, providers->filename);
        Progressive::Source content_source;
        if (content_enabled) {
            content_source = [providers](Progressive::Writer &writer) {
                run_content(providers->roots, providers->content, providers->limit, writer,
                    providers->restrict_content ? &providers->filename : nullptr, providers->typed_budget);
            };
        }
        Progressive::Ranker score;
        if (providers->ai.reranker) {
            score = [providers](const auto &passages, auto &scores, Progressive::Writer &writer) {
                return rerank(*providers, passages, scores, writer);
            };
        }
        Progressive::Source semantic_source;
        if (providers->ai.semantic) {
            semantic_source = [providers, joint_score = providers->joint ? score : Progressive::Ranker{}]
                (Progressive::Writer &writer) {
                run_semantic(providers->roots, providers->filename, providers->ai.semantic,
                    providers->ai_text, providers->joint ? PLANB_SEARCH_HYBRID_JOINT_PAIRS : providers->limit,
                    providers->ai.cancel, writer, joint_score);
            };
        }
        query->stream.start([providers](Progressive::Writer &writer) {
            run_filename(providers->roots, providers->filename, providers->limit, writer, providers->typed_budget);
        }, std::move(content_source), std::move(semantic_source),
            providers->joint ? Progressive::Ranker{} : std::move(score), providers->ai.rerank_limit,
            [providers](const Occurrence &occurrence, uint32_t kind) {
                return permits_occurrence(providers->roots, providers->predicates, occurrence, kind);
            });
        *out = query.release();
        return status(PLANB_SEARCH_OK);
    });
}

} // namespace

planb_search_status planb_search_hybrid_open(const planb_search_hybrid_options *options,
    planb_search_hybrid_query **out) {
    return open_hybrid(options, nullptr, false, nullptr, out);
}

planb_search_status planb_search_hybrid_open_ai(const planb_search_hybrid_options *options,
    const planb_search_hybrid_ai_options *ai, planb_search_hybrid_query **out) {
    return open_hybrid(options, ai, false, nullptr, out);
}

planb_search_status planb_search_hybrid_open_joint(const planb_search_hybrid_options *options,
    const planb_search_hybrid_ai_options *ai, planb_search_hybrid_query **out) {
    return open_hybrid(options, ai, true, nullptr, out);
}

planb_search_status planb_search_hybrid_open_predicates(const planb_search_hybrid_options *options,
    const planb_search_predicates *predicates, const planb_search_hybrid_ai_options *ai,
    planb_search_hybrid_query **out) {
    if (!predicates) {
        if (out)
            *out = nullptr;
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    }
    return open_hybrid(options, ai, true, predicates, out);
}

planb_search_status planb_search_hybrid_next(planb_search_hybrid_query *query,
    uint32_t timeout_ms, planb_search_hybrid_event **out) {
    if (!out)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    *out = nullptr;
    if (!query || timeout_ms > 300000)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    const auto result = boundary([&] {
        std::unique_ptr<planb_search_hybrid_event> event;
        const auto read = query->stream.next(timeout_ms, event);
        *out = event.release();
        return read;
    });
    if (result.code == PLANB_SEARCH_OUT_OF_MEMORY || result.code == PLANB_SEARCH_INTERNAL_ERROR)
        query->stream.cancel();
    return result;
}

void planb_search_hybrid_cancel(planb_search_hybrid_query *query) {
    if (query)
        query->stream.cancel();
}

void planb_search_hybrid_release(planb_search_hybrid_query *query) {
    delete query;
}

planb_search_status planb_search_hybrid_event_get(const planb_search_hybrid_event *event,
    planb_search_hybrid_event_info *out) {
    if (!event || !out || out->size < PLANB_SEARCH_HYBRID_EVENT_INFO_V1_SIZE)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    auto info = event->info;
    if (!event->basename.empty()) {
        info.basename = event->basename.data();
        info.basename_units = event->basename.size() - 1;
    }
    if (!event->path.empty()) {
        info.path = event->path.data();
        info.path_units = event->path.size() - 1;
    }
    if (event->content) {
        const auto &hit = *event->content;
        info.content = {PLANB_SEARCH_CONTENT_HIT_V1_SIZE, hit.location_kind, hit.location, 0,
            view(hit.url), view(hit.ipath), view(hit.mime_type), view(hit.title), view(hit.filename),
            view(hit.passage)};
    }
    *out = info;
    return status(PLANB_SEARCH_OK);
}

planb_search_status planb_search_hybrid_event_get_ai(const planb_search_hybrid_event *event,
    planb_search_hybrid_ai_event_info *out) {
    if (!event || !out || out->size < sizeof(*out))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    planb_search_hybrid_ai_event_info info{sizeof(info), 0, event->semantic_health, event->rerank_health, {}};
    if (event->semantic) {
        const auto &hit = *event->semantic;
        info.semantic = {sizeof(info.semantic), hit.similarity, {view(hit.path), view(hit.member), view(hit.revision)},
            hit.start_byte, view(hit.passage)};
    }
    *out = info;
    return status(PLANB_SEARCH_OK);
}

void planb_search_hybrid_event_release(planb_search_hybrid_event *event) {
    delete event;
}
