// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <planb/search.h>

#include "hybrid_sources.hpp"

#include <libffssw.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <new>
#include <utility>

namespace {

static_assert(sizeof(planb_search_status) == 16);
static_assert(sizeof(planb_search_capabilities) == PLANB_SEARCH_CAPABILITIES_V1_SIZE);
static_assert(sizeof(planb_search_engine_options) == PLANB_SEARCH_ENGINE_OPTIONS_V1_SIZE);
static_assert(sizeof(planb_search_root_options) == PLANB_SEARCH_ROOT_OPTIONS_V1_SIZE);
static_assert(sizeof(planb_search_query_options) == PLANB_SEARCH_QUERY_OPTIONS_V1_SIZE);
static_assert(sizeof(planb_search_query_info) == PLANB_SEARCH_QUERY_INFO_V1_SIZE);
static_assert(sizeof(planb_search_hit) == 8);
static_assert(FFSSW_ABI_VERSION == 2);

constexpr uint64_t capabilities = PLANB_SEARCH_CAP_FOLDER | PLANB_SEARCH_CAP_HYBRID
#ifdef PLANB_SEARCH_ENABLE_REGEX
    | PLANB_SEARCH_CAP_REGEX
#endif
    ;

#ifdef _WIN32
constexpr uint32_t path_encoding = PLANB_SEARCH_PATH_WINDOWS_UTF16;
#else
constexpr uint32_t path_encoding = PLANB_SEARCH_PATH_LINUX_ESCAPED_UTF16;
#endif

struct EngineState {
    std::atomic<bool> closing{false};
};
std::atomic<uint64_t> next_root_id{1};

using Index = std::unique_ptr<ffssw_index, decltype(&ffssw_index_release)>;
using Cursor = std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)>;

constexpr planb_search_status status(planb_search_code code) noexcept {
    return {code, PLANB_SEARCH_DOMAIN_SDK, 0, 0};
}

planb_search_status provider_status(ffssw_status detail) noexcept {
    planb_search_code code;
    switch (detail) {
    case FFSSW_OK: return status(PLANB_SEARCH_OK);
    case FFSSW_PARTIAL: code = PLANB_SEARCH_PARTIAL; break;
    case FFSSW_INVALID_ARGUMENT: code = PLANB_SEARCH_INVALID_ARGUMENT; break;
    case FFSSW_OUT_OF_MEMORY: code = PLANB_SEARCH_OUT_OF_MEMORY; break;
    case FFSSW_CANCELLED: code = PLANB_SEARCH_CANCELLED; break;
    case FFSSW_IO_ERROR: code = PLANB_SEARCH_IO_ERROR; break;
    case FFSSW_UNSUPPORTED: code = PLANB_SEARCH_UNSUPPORTED; break;
    case FFSSW_ACCESS_DENIED: code = PLANB_SEARCH_ACCESS_DENIED; break;
    case FFSSW_SHUTDOWN: code = PLANB_SEARCH_SHUTDOWN; break;
    case FFSSW_BUFFER_TOO_SMALL: code = PLANB_SEARCH_BUFFER_TOO_SMALL; break;
    default: code = PLANB_SEARCH_INTERNAL_ERROR; break;
    }
    return {code, PLANB_SEARCH_DOMAIN_FFSSW, detail, 0};
}

uint32_t hit_kind(uint32_t kind) noexcept {
    switch (kind) {
    case FFSSW_INVENTORY_KIND_FILE: return PLANB_SEARCH_KIND_FILE;
    case FFSSW_INVENTORY_KIND_DIRECTORY: return PLANB_SEARCH_KIND_DIRECTORY;
    default: return PLANB_SEARCH_KIND_UNKNOWN;
    }
}

bool has_size(const void *argument, size_t required) noexcept {
    uint32_t size = 0;
    if (argument)
        std::memcpy(&size, argument, sizeof(size));
    return size >= required;
}

template <typename Options>
bool read_options(const Options *options, Options &input) noexcept {
    if (!has_size(options, sizeof(input)))
        return false;
    std::memcpy(&input, options, sizeof(input));
    return true;
}

template <typename Operation>
planb_search_status boundary(Operation operation) noexcept {
    try {
        return operation();
    } catch (const std::bad_alloc &) {
        return status(PLANB_SEARCH_OUT_OF_MEMORY);
    } catch (...) {
        return status(PLANB_SEARCH_INTERNAL_ERROR);
    }
}

} // namespace

struct planb_search_engine {
    std::shared_ptr<EngineState> state = std::make_shared<EngineState>();
};

struct planb_search_root {
    std::shared_ptr<EngineState> state;
    planb::hybrid::RootSnapshot snapshot;
};

struct planb_search_query {
    Cursor cursor;
    planb_search_query_info info;
    std::atomic<bool> cancelled{false};
};

uint32_t planb_search_get_abi_version(void) {
    return PLANB_SEARCH_ABI_VERSION;
}

planb_search_status planb_search_get_capabilities(planb_search_capabilities *out) {
    if (!has_size(out, sizeof(*out)))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    *out = {PLANB_SEARCH_CAPABILITIES_V1_SIZE, path_encoding, capabilities};
    return status(PLANB_SEARCH_OK);
}

planb_search_status planb_search_engine_open(
    const planb_search_engine_options *options, planb_search_engine **out) {
    if (out)
        *out = nullptr;
    planb_search_engine_options input;
    if (!out || !read_options(options, input) || input.reserved)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    if (input.abi_version != PLANB_SEARCH_ABI_VERSION)
        return status(PLANB_SEARCH_ABI_MISMATCH);
    if (input.required_capabilities & ~capabilities)
        return status(PLANB_SEARCH_UNSUPPORTED);
    return boundary([&] {
        uint32_t abi = 0;
        const auto result = ffssw_get_abi_version(&abi);
        if (result != FFSSW_OK)
            return provider_status(result);
        if (abi != FFSSW_ABI_VERSION || std::strcmp(ffssw_get_version(), PLANB_FFSSW_VERSION) != 0)
            return status(PLANB_SEARCH_ABI_MISMATCH);
        *out = new planb_search_engine;
        return status(PLANB_SEARCH_OK);
    });
}

void planb_search_engine_shutdown(planb_search_engine *engine) {
    if (engine)
        engine->state->closing.store(true);
}

void planb_search_engine_release(planb_search_engine *engine) {
    planb_search_engine_shutdown(engine);
    delete engine;
}

planb_search_status planb_search_root_open(planb_search_engine *engine,
    const planb_search_root_options *options, planb_search_root **out) {
    if (out)
        *out = nullptr;
    planb_search_root_options input;
    if (!out || !engine || !read_options(options, input))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    if (engine->state->closing.load())
        return status(PLANB_SEARCH_SHUTDOWN);
    if (input.kind != PLANB_SEARCH_ROOT_FOLDER)
        return status(PLANB_SEARCH_UNSUPPORTED);
    return boundary([&] {
        std::u16string path;
        std::optional<planb::hybrid::SourceIdentity> identity;
        if (input.path && input.path_units && input.path_units <= FFSSW_QUERY_MAX_TERM_UNITS &&
            std::find(input.path, input.path + input.path_units, 0) == input.path + input.path_units) {
            path = planb::hybrid::canonical_root_path(input.path, input.path_units);
            identity = planb::hybrid::capture_root_identity(path);
        }
        ffssw_index *index = nullptr;
        uint64_t skipped = 0;
        const auto result = ffssw_open_folder(input.path, input.path_units, input.cancel,
            input.context, &index, &skipped);
        Index owner(index, ffssw_index_release);
        if (result == FFSSW_OK || result == FFSSW_PARTIAL) {
            ffssw_generation generation{};
            const auto observed = ffssw_get_generation(index, &generation);
            if (observed != FFSSW_OK)
                return provider_status(observed);
            const planb_search_query_info info{PLANB_SEARCH_QUERY_INFO_V1_SIZE, 0,
                next_root_id.fetch_add(1, std::memory_order_relaxed), generation.generation, skipped};
            if (identity != planb::hybrid::capture_root_identity(path))
                identity.reset();
            *out = new planb_search_root{engine->state,
                {std::move(owner), info, std::move(path), identity}};
        }
        return provider_status(result);
    });
}

planb_search_status planb::hybrid::retain_root(const planb_search_root &root, RootSnapshot &out) {
    if (root.state->closing.load())
        return status(PLANB_SEARCH_SHUTDOWN);
    if (root.snapshot.absolute_path.empty())
        return status(PLANB_SEARCH_IO_ERROR);
    out = root.snapshot;
    return status(PLANB_SEARCH_OK);
}

planb_search_status planb::hybrid::translate_provider(ffssw_status detail) noexcept {
    return provider_status(detail);
}

planb_search_status planb::hybrid::open_cursor(const ffssw_index *index,
    const planb_search_query_options &input, Cursor &out) {
    constexpr uint32_t known_flags = PLANB_SEARCH_QUERY_IGNORE_CASE |
        PLANB_SEARCH_QUERY_FILES_ONLY | PLANB_SEARCH_QUERY_DIRECTORIES_ONLY |
        PLANB_SEARCH_QUERY_FULL_PATH | PLANB_SEARCH_QUERY_WILDCARD | PLANB_SEARCH_QUERY_REGEX;
    if (input.flags & ~known_flags)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    uint32_t flags = 0;
    if (input.flags & PLANB_SEARCH_QUERY_FILES_ONLY)
        flags |= FFSSW_QUERY_FILES_ONLY;
    if (input.flags & PLANB_SEARCH_QUERY_DIRECTORIES_ONLY)
        flags |= FFSSW_QUERY_DIRECTORIES_ONLY;
    if (input.flags & PLANB_SEARCH_QUERY_FULL_PATH)
        flags |= FFSSW_QUERY_FULL_PATH;
    if (input.flags & PLANB_SEARCH_QUERY_WILDCARD)
        flags |= FFSSW_QUERY_WILDCARD;
    if (input.flags & PLANB_SEARCH_QUERY_REGEX)
        flags |= FFSSW_QUERY_REGEX;
    const uint32_t mode = input.flags & PLANB_SEARCH_QUERY_IGNORE_CASE
        ? FFSSW_MATCH_IGNORE_CASE : FFSSW_MATCH_EXACT;

    const ffssw_query_term term{input.text, input.text_units};
    const ffssw_query_options backend_options{FFSSW_QUERY_OPTIONS_V1_SIZE, flags, mode, 0,
        &term, 1, FFSSW_QUERY_AND, input.extension, input.extension_units};
    ffssw_query *cursor = nullptr;
    const auto result = ffssw_query_create_ex(index, &backend_options, &cursor);
    out.reset(cursor);
    return provider_status(result);
}

planb_search_status planb_search_query_open(const planb_search_root *root,
    const planb_search_query_options *options, planb_search_query **out) {
    if (out)
        *out = nullptr;
    planb_search_query_options input;
    if (!out || !root || !read_options(options, input))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    if (root->state->closing.load())
        return status(PLANB_SEARCH_SHUTDOWN);
    return boundary([&] {
        Cursor cursor(nullptr, ffssw_query_release);
        const auto result = planb::hybrid::open_cursor(root->snapshot.index.get(), input, cursor);
        if (result.code == PLANB_SEARCH_OK)
            *out = new planb_search_query{std::move(cursor), root->snapshot.info};
        return result;
    });
}

planb_search_status planb_search_query_get_info(const planb_search_query *query,
    planb_search_query_info *out) {
    if (!query || !has_size(out, sizeof(*out)))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    *out = query->info;
    return status(PLANB_SEARCH_OK);
}

void planb_search_query_cancel(planb_search_query *query) {
    if (query) {
        query->cancelled.store(true);
        ffssw_query_cancel(query->cursor.get());
    }
}

planb_search_status planb_search_query_next(planb_search_query *query, planb_search_hit *hits,
    size_t capacity, size_t *written, planb_search_cancel_fn cancel, void *context) {
    if (written)
        *written = 0;
    if (!query || !hits || !capacity || capacity > PLANB_SEARCH_PAGE_MAX || !written)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    if (query->cancelled.load())
        return status(PLANB_SEARCH_CANCELLED);

    return boundary([&] {
        std::array<ffssw_entry_id, PLANB_SEARCH_PAGE_MAX> ids;
        size_t count = 0;
        const auto result = ffssw_query_next(query->cursor.get(), ids.data(), capacity, &count);
        if (result != FFSSW_OK)
            return provider_status(result);

        std::array<planb_search_hit, PLANB_SEARCH_PAGE_MAX> page;
        for (size_t i = 0; i < count; ++i) {
            ffssw_inventory_entry entry{};
            entry.size = FFSSW_INVENTORY_ENTRY_V1_SIZE;
            const auto observed = ffssw_inventory_get_entry(query->cursor.get(), ids[i], &entry);
            if (observed != FFSSW_OK) {
                planb_search_query_cancel(query);
                return provider_status(observed);
            }
            page[i] = {ids[i], hit_kind(entry.kind)};
        }
        if (count && cancel) {
            // If a C++ caller violates the callback contract, retire the consumed page.
            try {
                if (cancel(context))
                    planb_search_query_cancel(query);
            } catch (...) {
                planb_search_query_cancel(query);
                throw;
            }
        }
        if (query->cancelled.load())
            return status(PLANB_SEARCH_CANCELLED);
        std::copy_n(page.data(), count, hits);
        *written = count;
        return status(PLANB_SEARCH_OK);
    });
}

namespace {

using CopyHit = decltype(&ffssw_name_copy);

planb_search_status copy_hit(CopyHit copy, const planb_search_query *query, planb_search_entry_id id,
    uint16_t *buffer, size_t capacity, size_t *required) noexcept {
    if (required)
        *required = 0;
    if (!query || !id || !required || (!buffer && capacity))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    return boundary([&] {
        return provider_status(copy(query->cursor.get(), id, buffer, capacity, required));
    });
}

} // namespace

planb_search_status planb_search_hit_name(const planb_search_query *query,
    planb_search_entry_id id, uint16_t *buffer, size_t capacity, size_t *required) {
    return copy_hit(ffssw_name_copy, query, id, buffer, capacity, required);
}

planb_search_status planb_search_hit_path(const planb_search_query *query,
    planb_search_entry_id id, uint16_t *buffer, size_t capacity, size_t *required) {
    return copy_hit(ffssw_path_copy, query, id, buffer, capacity, required);
}

void planb_search_root_release(planb_search_root *root) {
    delete root;
}

void planb_search_query_release(planb_search_query *query) {
    delete query;
}
