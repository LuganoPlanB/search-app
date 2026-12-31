#include "content.hpp"
#include "recoll_response.hpp"

#include <algorithm>
#include <limits>

using namespace planb::content;

static_assert(sizeof(planb_search_content_options) == PLANB_SEARCH_CONTENT_OPTIONS_V1_SIZE);
static_assert(sizeof(planb_search_content_run) == PLANB_SEARCH_CONTENT_RUN_V1_SIZE);
static_assert(sizeof(planb_search_content_query_options) == PLANB_SEARCH_CONTENT_QUERY_OPTIONS_V1_SIZE);
static_assert(sizeof(planb_search_content_hit) == PLANB_SEARCH_CONTENT_HIT_V1_SIZE);

struct planb_search_content_report {
    std::string json;
};

struct planb_search_content_results {
    std::vector<ContentHit> hits;
    uint32_t location_kind = PLANB_SEARCH_CONTENT_LOCATION_UNKNOWN;
    bool has_more = false;
};

namespace {

bool valid_path(const uint16_t *path, size_t units) noexcept {
    return path && units > 0 && units < 32768 && std::find(path, path + units, 0) == path + units;
}

bool read_run(const planb_search_content_run *run, planb_search_content_run &input) noexcept {
    return read_options(run, input) && input.timeout_ms > 0 && input.timeout_ms <= 300000;
}

#ifdef _WIN32
template <typename Operation>
planb_search_status run_on_profile(planb_search_content &content, const planb_search_content_run &run,
                                   Operation operation) noexcept {
    return boundary([&] {
        std::unique_lock lock(content.operation, std::try_to_lock);
        if (!lock.owns_lock())
            return status(PLANB_SEARCH_BUSY);
        if (run.cancel && run.cancel(run.context))
            return status(PLANB_SEARCH_CANCELLED);
        const auto result = validate_bundle(content.bundle);
        return result.code == PLANB_SEARCH_OK ? operation() : result;
    });
}
#endif

planb_search_utf8_view view(const std::string &text) noexcept {
    return {text.c_str(), text.size()};
}

} // namespace

planb_search_status planb_search_content_open(const planb_search_content_options *options,
                                             planb_search_content **out) {
    if (!out)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    *out = nullptr;
    planb_search_content_options input{};
    if (!read_options(options, input) || input.reserved ||
        !valid_path(input.bundle_path, input.bundle_path_units) ||
        !valid_path(input.profile_path, input.profile_path_units))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
#ifdef _WIN32
    return boundary([&] { return open_windows(input, out); });
#else
    return status(PLANB_SEARCH_UNSUPPORTED);
#endif
}

void planb_search_content_release(planb_search_content *content) {
    delete content;
}

planb_search_status planb_search_content_probe(planb_search_content *content,
    const planb_search_content_run *run, planb_search_content_report **out) {
    if (!out)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    *out = nullptr;
    planb_search_content_run input{};
    if (!content || !read_run(run, input))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
#ifdef _WIN32
    return run_on_profile(*content, input, [&] {
        ProcessOutput output;
        const auto result = run_process(*content, content->bundle / L"Share/filters/python/python.exe",
            {L"-B", (content->bundle / L"Share/capabilities/recoll_capabilities.py").native(),
             L"--profile", content->profile.native()}, input, output);
        if (result.code != PLANB_SEARCH_OK)
            return result;
        // The pinned Plan A entry point emits one schema-1 JSON object.
        if ((output.exit_code == 0 || output.exit_code == 2) && !output.text.empty())
            *out = new planb_search_content_report{std::move(output.text)};
        return output.exit_code == 0 && *out ? status(PLANB_SEARCH_OK) :
            status(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_DOMAIN_RECOLL, PLANB_SEARCH_RECOLL_PROCESS_FAILED);
    });
#else
    return status(PLANB_SEARCH_UNSUPPORTED);
#endif
}

const char *planb_search_content_report_json(const planb_search_content_report *report, size_t *bytes) {
    if (bytes)
        *bytes = report ? report->json.size() : 0;
    return report ? report->json.c_str() : nullptr;
}

void planb_search_content_report_release(planb_search_content_report *report) {
    delete report;
}

planb_search_status planb_search_content_index(planb_search_content *content,
    const planb_search_content_file *files, size_t count, const planb_search_content_run *run) {
    planb_search_content_run input{};
    if (!content || !read_run(run, input) || !files || count == 0 || count > PLANB_SEARCH_CONTENT_BATCH_MAX)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    for (size_t i = 0; i < count; ++i)
        if (!valid_path(files[i].path, files[i].path_units))
            return status(PLANB_SEARCH_INVALID_ARGUMENT);
#ifdef _WIN32
    return run_on_profile(*content, input, [&] { return index_windows(*content, files, count, input); });
#else
    return status(PLANB_SEARCH_UNSUPPORTED);
#endif
}

planb_search_status planb_search_content_query(planb_search_content *content,
    const planb_search_content_query_options *options, const planb_search_content_run *run,
    planb_search_content_results **out) {
    if (!out)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    *out = nullptr;
    planb_search_content_run timing{};
    planb_search_content_query_options input{};
    if (!content || !read_run(run, timing) || !read_options(options, input) || input.reserved ||
        input.mode > PLANB_SEARCH_CONTENT_RECOLL_SYNTAX || input.location_kind > PLANB_SEARCH_CONTENT_LOCATION_LINE ||
        !input.text || input.text_bytes == 0 || input.text_bytes > PLANB_SEARCH_CONTENT_TEXT_MAX ||
        input.limit == 0 || input.limit > PLANB_SEARCH_CONTENT_PAGE_MAX ||
        input.offset > static_cast<uint32_t>(std::numeric_limits<int>::max()) - input.limit - 1)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    const std::string_view text(input.text, input.text_bytes);
    if (!valid_utf8(text) || text.find_first_not_of(" \t\r\n") == std::string_view::npos)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
#ifdef _WIN32
    return run_on_profile(*content, timing, [&] {
        const auto query = input.mode == PLANB_SEARCH_CONTENT_LITERAL ? literal_terms(text) : std::string(text);
        if (query.empty())
            return status(PLANB_SEARCH_INVALID_ARGUMENT);
        ProcessOutput output;
        const auto result = query_windows(*content, query, input, timing, output);
        if (result.code != PLANB_SEARCH_OK)
            return result;
        auto page = std::make_unique<planb_search_content_results>();
        page->location_kind = input.location_kind == 0 ? PLANB_SEARCH_CONTENT_LOCATION_PAGE : input.location_kind;
        if (!parse_recoll_output(output.text, input.offset, input.limit + 1, page->hits))
            return status(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_DOMAIN_RECOLL, PLANB_SEARCH_RECOLL_PROTOCOL_ERROR);
        page->has_more = page->hits.size() > input.limit;
        if (page->has_more)
            page->hits.pop_back();
        *out = page.release();
        return status(PLANB_SEARCH_OK);
    });
#else
    return status(PLANB_SEARCH_UNSUPPORTED);
#endif
}

size_t planb_search_content_results_count(const planb_search_content_results *results, int *has_more) {
    if (has_more)
        *has_more = results && results->has_more;
    return results ? results->hits.size() : 0;
}

planb_search_status planb_search_content_results_hit(const planb_search_content_results *results,
                                                     size_t index, planb_search_content_hit *out) {
    uint32_t size = 0;
    if (out)
        std::memcpy(&size, out, sizeof(size));
    if (!results || index >= results->hits.size() || size < sizeof(*out))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    const auto &hit = results->hits[index];
    const planb_search_content_hit value{PLANB_SEARCH_CONTENT_HIT_V1_SIZE,
        hit.location ? results->location_kind : PLANB_SEARCH_CONTENT_LOCATION_UNKNOWN, hit.location, 0,
        view(hit.url), view(hit.ipath), view(hit.mime_type), view(hit.title), view(hit.filename), view(hit.passage)};
    std::memcpy(out, &value, sizeof(value));
    return status(PLANB_SEARCH_OK);
}

void planb_search_content_results_release(planb_search_content_results *results) {
    delete results;
}
