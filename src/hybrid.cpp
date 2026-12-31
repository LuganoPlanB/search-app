#include "hybrid_sources.hpp"

#include "content.hpp"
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

} // namespace

struct planb_search_hybrid_query {
    Progressive stream;
    planb_search_hybrid_query(const planb_search_hybrid_options &options, const FilenameOptions &name)
        : stream(options.query_id, options.queue_capacity,
            std::u16string(name.term.begin(), name.term.end()), name.flags) {}
};

planb_search_status planb_search_hybrid_open(const planb_search_hybrid_options *options,
    planb_search_hybrid_query **out) {
    if (!out)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    *out = nullptr;
    planb_search_hybrid_options input{};
    if (!read_options(options, input) || !input.query_id || !input.limit_per_source ||
        input.limit_per_source > PLANB_SEARCH_HYBRID_LIMIT_MAX || !input.queue_capacity ||
        input.queue_capacity > PLANB_SEARCH_HYBRID_QUEUE_MAX || !input.sources ||
        !input.source_count || input.source_count > PLANB_SEARCH_HYBRID_ROOTS_MAX ||
        (!input.content && input.content_timeout_ms))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    return boundary([&] {
        auto providers = std::make_shared<Providers>();
        if (!read_filename(input.filename, providers->filename) ||
            (input.content && !read_content(input.content, input.content_timeout_ms, providers->content)))
            return status(PLANB_SEARCH_INVALID_ARGUMENT);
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

        auto query = std::make_unique<planb_search_hybrid_query>(input, providers->filename);
        Progressive::Source content_source;
        if (content_enabled) {
            content_source = [providers](Progressive::Writer &writer) {
                run_content(providers->roots, providers->content, providers->limit, writer);
            };
        }
        query->stream.start([providers](Progressive::Writer &writer) {
            run_filename(providers->roots, providers->filename, providers->limit, writer);
        }, std::move(content_source));
        *out = query.release();
        return status(PLANB_SEARCH_OK);
    });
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

void planb_search_hybrid_event_release(planb_search_hybrid_event *event) {
    delete event;
}
