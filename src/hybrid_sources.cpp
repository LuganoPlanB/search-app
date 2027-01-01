// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "hybrid_sources.hpp"

#include "content.hpp"
#include "llm_internal.hpp"
#include "semantic_query.hpp"
#include "semantic_storage.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <numeric>
#include <set>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace planb::hybrid {
namespace {

namespace fs = std::filesystem;
using content::status;

constexpr size_t path_units_max = 32767;
constexpr uint32_t page_size = 16;
constexpr uint32_t typed_filename_scan_max = 4096;
constexpr uint32_t typed_content_scan_max = 256;

struct NativeLocator {
    std::u16string path;
    SourceIdentity identity;
    int64_t modified_day;
};

#ifdef _WIN32
constexpr char16_t separator = u'\\';
constexpr size_t content_bytes_max = 64 * 1024;

fs::path native_path(std::u16string_view path) { return fs::path(path); }

std::optional<NativeLocator> native_locator(const fs::path &path, bool directory, bool access = false) {
    auto native = path.native();
    if (!native.starts_with(L"\\\\?\\"))
        native.insert(0, L"\\\\?\\");
    const auto flags = FILE_FLAG_OPEN_REPARSE_POINT |
        (directory ? FILE_FLAG_BACKUP_SEMANTICS : FILE_ATTRIBUTE_NORMAL);
    const DWORD desired = !access ? 0 : directory ? FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES :
        FILE_READ_DATA | FILE_READ_ATTRIBUTES;
    auto raw = CreateFileW(native.c_str(), desired, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, flags, nullptr);
    if (raw == INVALID_HANDLE_VALUE)
        return std::nullopt;
    content::Handle handle(raw);
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileType(raw) != FILE_TYPE_DISK || !GetFileInformationByHandle(raw, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != directory)
        return std::nullopt;

    const auto units = GetFinalPathNameByHandleW(raw, nullptr, 0,
        FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (units <= 4 || units > path_units_max + 5)
        return std::nullopt;
    std::wstring absolute(units, L'\0');
    const auto written = GetFinalPathNameByHandleW(raw, absolute.data(), units,
        FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (written >= units || written < 7 || !absolute.starts_with(L"\\\\?\\") ||
        absolute[5] != L':' || absolute[6] != L'\\')
        return std::nullopt;
    std::u16string result(absolute.begin() + 4, absolute.begin() + written);
    if (result[0] >= u'a' && result[0] <= u'z')
        result[0] -= u'a' - u'A';
    const auto timestamp = (uint64_t(info.ftLastWriteTime.dwHighDateTime) << 32) |
        info.ftLastWriteTime.dwLowDateTime;
    // FILETIME days start at UTC 1601-01-01. The Unix epoch is 134774 days later.
    const auto day = static_cast<int64_t>(timestamp / UINT64_C(864000000000)) - 134774;
    return NativeLocator{std::move(result), {info.dwVolumeSerialNumber,
        (uint64_t(info.nFileIndexHigh) << 32) | info.nFileIndexLow, 0}, day};
}
#else
constexpr char16_t separator = u'/';

std::u16string reversible_path(std::string_view bytes) {
    std::u16string result;
    for (size_t pos = 0; pos < bytes.size();) {
        uint32_t value = 0;
        const auto start = pos;
        if (!text::utf8_next(bytes, pos, value)) {
            result.push_back(static_cast<char16_t>(0xdc00 + static_cast<unsigned char>(bytes[start])));
            pos = start + 1;
        } else if (value <= 0xffff) {
            result.push_back(static_cast<char16_t>(value));
        } else {
            value -= 0x10000;
            result.push_back(static_cast<char16_t>(0xd800 + (value >> 10)));
            result.push_back(static_cast<char16_t>(0xdc00 + (value & 0x3ff)));
        }
    }
    return result;
}

fs::path native_path(std::u16string_view path) {
    std::string bytes;
    size_t start = 0;
    for (size_t i = 0; i < path.size(); ++i) {
        if (path[i] >= 0xd800 && path[i] <= 0xdbff && i + 1 < path.size() &&
            path[i + 1] >= 0xdc00 && path[i + 1] <= 0xdfff) {
            ++i;
        } else if (path[i] >= 0xdc80 && path[i] <= 0xdcff) {
            bytes += fs::path(path.substr(start, i - start)).native();
            bytes.push_back(static_cast<char>(path[i] - 0xdc00));
            start = i + 1;
        }
    }
    bytes += fs::path(path.substr(start)).native();
    return fs::path(std::move(bytes));
}

std::optional<NativeLocator> native_locator(const fs::path &path, bool directory, bool access = false) {
    std::error_code error;
    const auto canonical = fs::canonical(path, error);
    if (error || canonical != path)
        return std::nullopt;
    struct stat info{};
    if (access) {
        const int flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | (directory ? O_DIRECTORY : 0);
        const int file = ::open(path.c_str(), flags);
        if (file < 0)
            return std::nullopt;
        const auto checked = ::fstat(file, &info);
        ::close(file);
        if (checked != 0)
            return std::nullopt;
    } else if (::lstat(path.c_str(), &info) != 0) {
        return std::nullopt;
    }
    if (directory ? !S_ISDIR(info.st_mode) : !S_ISREG(info.st_mode))
        return std::nullopt;
    const auto day = std::chrono::floor<std::chrono::days>(std::chrono::seconds(info.st_mtime)).count();
    return NativeLocator{reversible_path(path.native()), {static_cast<uint64_t>(info.st_dev),
        static_cast<uint64_t>(info.st_ino), 0}, day};
}
#endif

bool matches_identity(const Occurrence &occurrence, const NativeLocator &located) {
#ifdef _WIN32
    return occurrence.identity == located.identity;
#else
    // FFSSW inventory uses scan-local Linux namespaces. Its low field is
    // the comparable inode at this verified ordered path.
    return occurrence.identity.low == located.identity.low;
#endif
}

std::u16string absolute_child(std::u16string_view root, std::u16string_view path) {
    std::u16string result(root);
    if (result.back() != separator)
        result.push_back(separator);
    result.append(path);
    return result;
}

void interrupt_cursor(void *cursor) noexcept {
    ffssw_query_cancel(static_cast<ffssw_query *>(cursor));
}

planb_search_status read_text(decltype(&ffssw_name_copy) copy, const ffssw_query *cursor,
    ffssw_entry_id id, std::u16string &out) {
    size_t units = 0;
    const auto measured = copy(cursor, id, nullptr, 0, &units);
    if (measured != FFSSW_BUFFER_TOO_SMALL)
        return translate_provider(measured);
    if (!units || units > path_units_max + 1)
        return status(PLANB_SEARCH_PARTIAL);
    std::vector<uint16_t> buffer(units);
    const auto copied = copy(cursor, id, buffer.data(), buffer.size(), &units);
    if (copied == FFSSW_OK)
        out.assign(buffer.begin(), buffer.end() - 1);
    return translate_provider(copied);
}

planb_search_status read_physical(const RootSnapshot &root, const ffssw_query *cursor,
    ffssw_entry_id id, Hit &hit, uint32_t *flags = nullptr) {
    ffssw_inventory_entry entry{};
    entry.size = FFSSW_INVENTORY_ENTRY_V1_SIZE;
    if (const auto result = ffssw_inventory_get_entry(cursor, id, &entry); result != FFSSW_OK)
        return translate_provider(result);
    hit.kind = entry.kind == FFSSW_INVENTORY_KIND_FILE ? PLANB_SEARCH_KIND_FILE :
        entry.kind == FFSSW_INVENTORY_KIND_DIRECTORY ? PLANB_SEARCH_KIND_DIRECTORY :
        PLANB_SEARCH_KIND_UNKNOWN;
    if (flags)
        *flags = entry.flags;
    auto &occurrence = hit.occurrence;
    occurrence.root_id = root.info.root_id;
    occurrence.generation = root.info.generation;
    occurrence.identity = {entry.identity.scope, entry.identity.low, entry.identity.high};
#ifndef _WIN32
    // The pinned Linux folder provider stores an inode in low and allocates
    // scope and namespace ordinals per scan. At a canonical absolute path,
    // use the inode as the cross-root discriminator and retain the full
    // ffssw identity with the row's pinned provenance.
    occurrence.cross_root_identity = SourceIdentity{0, entry.identity.low, 0};
#endif
    auto result = read_text(ffssw_path_copy, cursor, id, occurrence.path);
    if (result.code != PLANB_SEARCH_OK)
        return result;
    if (root.absolute_path.size() + occurrence.path.size() + 1 > path_units_max)
        return status(PLANB_SEARCH_PARTIAL);
    occurrence.absolute_path = absolute_child(root.absolute_path, occurrence.path);
    if (hit.basename.empty())
        result = read_text(ffssw_name_copy, cursor, id, hit.basename);
    return result;
}

template <typename Visit>
bool walk_names(const RootSnapshot &root, const planb_search_query_options &options,
    Progressive::Writer &writer, Visit visit) {
    if (writer.cancelled())
        return false;
    Cursor cursor(nullptr, ffssw_query_release);
    if (const auto result = open_cursor(root.index.get(), options, cursor); result.code != PLANB_SEARCH_OK)
        return writer.error(root.info.root_id, result);
    const Progressive::Writer::Interrupt interrupt(writer, interrupt_cursor, cursor.get());
    std::array<ffssw_entry_id, page_size> page;
    while (!writer.cancelled()) {
        size_t written = 0;
        const auto result = ffssw_query_next(cursor.get(), page.data(), page.size(), &written);
        if (result != FFSSW_OK)
            return !writer.cancelled() && writer.error(root.info.root_id, translate_provider(result));
        if (!written)
            return true;
        for (size_t i = 0; i < written; ++i)
            if (!visit(cursor.get(), page[i]))
                return false;
    }
    return false;
}

planb_search_status resolve_physical(const RootSnapshot &root, const NativeLocator &located,
    const FilenameOptions *filters, Progressive::Writer &writer, Hit &hit) {
    if (filters && (filters->flags & PLANB_SEARCH_QUERY_DIRECTORIES_ONLY))
        return status(PLANB_SEARCH_OK);
    auto prefix = root.absolute_path;
    if (prefix.back() != separator)
        prefix.push_back(separator);
    if (!located.path.starts_with(prefix) || located.path.size() == prefix.size())
        return status(PLANB_SEARCH_OK);
    const auto relative = std::u16string_view(located.path).substr(prefix.size());
    const std::vector<uint16_t> units(relative.begin(), relative.end());
    planb_search_query_options options{PLANB_SEARCH_QUERY_OPTIONS_V1_SIZE,
        PLANB_SEARCH_QUERY_FULL_PATH | PLANB_SEARCH_QUERY_FILES_ONLY,
        units.data(), units.size(), nullptr, 0};
    if (filters) {
        const auto requested = filters->get();
        if (requested.flags & (PLANB_SEARCH_QUERY_FULL_PATH | PLANB_SEARCH_QUERY_REGEX | PLANB_SEARCH_QUERY_WILDCARD))
            options = requested;
        else {
            options.flags |= requested.flags & PLANB_SEARCH_QUERY_IGNORE_CASE;
            options.extension = requested.extension;
            options.extension_units = requested.extension_units;
        }
    }
    Cursor cursor(nullptr, ffssw_query_release);
    auto result = open_cursor(root.index.get(), options, cursor);
    if (result.code != PLANB_SEARCH_OK)
        return result;
    const Progressive::Writer::Interrupt interrupt(writer, interrupt_cursor, cursor.get());
    std::array<ffssw_entry_id, page_size> page;
    while (!writer.cancelled()) {
        size_t written = 0;
        if (const auto next = ffssw_query_next(cursor.get(), page.data(), page.size(), &written);
            next != FFSSW_OK)
            return translate_provider(next);
        if (!written)
            break;
        for (size_t i = 0; i < written; ++i) {
            Hit candidate{};
            uint32_t flags = 0;
            result = read_physical(root, cursor.get(), page[i], candidate, &flags);
            if (result.code != PLANB_SEARCH_OK)
                return result;
            if (candidate.occurrence.path != relative ||
                !matches_identity(candidate.occurrence, located) ||
                !(flags & FFSSW_INVENTORY_REGULAR_FILE))
                continue;
            candidate.rank = hit.rank;
            hit = std::move(candidate);
            return status(PLANB_SEARCH_OK);
        }
    }
    return status(writer.cancelled() ? PLANB_SEARCH_CANCELLED : PLANB_SEARCH_OK);
}

#ifdef _WIN32
planb_search_status resolve_content(const RootSnapshot &root, const planb_search_content_hit &row,
    const FilenameOptions *filters, Progressive::Writer &writer, Hit &hit) {
    const auto native = content::local_file_url_path({row.url.data, row.url.bytes});
    if (native.empty())
        return status(PLANB_SEARCH_OK);
    const auto located = native_locator(native.lexically_normal(), false);
    if (!located || (filters && !semantic::readable_source(native)))
        return status(PLANB_SEARCH_OK);
    const auto result = resolve_physical(root, *located, filters, writer, hit);
    if (result.code != PLANB_SEARCH_OK || !hit.occurrence.root_id)
        return result;
    const auto bytes = row.url.bytes + row.ipath.bytes + row.mime_type.bytes +
        row.title.bytes + row.filename.bytes + row.passage.bytes;
    if (bytes > content_bytes_max)
        return status(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_DOMAIN_RECOLL, PLANB_SEARCH_RECOLL_OUTPUT_LIMIT);
    hit.content = ContentMatch{{row.url.data, row.url.bytes},
        {row.ipath.data, row.ipath.bytes}, {row.mime_type.data, row.mime_type.bytes},
        {row.title.data, row.title.bytes}, {row.filename.data, row.filename.bytes},
        {row.passage.data, row.passage.bytes}, row.location_kind, row.location};
    return result;
}
#endif

} // namespace

std::u16string canonical_root_path(const uint16_t *path, size_t units) {
#ifdef _WIN32
    const auto preferred = fs::path(std::wstring(path, path + units)).make_preferred().lexically_normal();
    if (auto actual = native_locator(preferred, true))
        return std::move(actual->path);
    auto result = preferred.u16string();
    if (!result.empty() && result.front() >= u'a' && result.front() <= u'z')
        result.front() -= u'a' - u'A';
    return result;
#else
    std::u16string absolute(path, path + units);
    if (absolute.front() != separator) {
        std::error_code error;
        const auto cwd = fs::current_path(error);
        if (error)
            return {};
        absolute = absolute_child(reversible_path(cwd.native()), absolute);
    }
    std::u16string result(1, separator);
    for (size_t i = 1; i < absolute.size();) {
        const auto start = i;
        while (i < absolute.size() && absolute[i] != separator)
            ++i;
        const auto component = std::u16string_view(absolute).substr(start, i - start);
        if (component == u"..") {
            const auto previous = result.find_last_of(separator);
            result.resize(std::max(size_t{1}, previous));
        } else if (!component.empty() && component != u".") {
            if (result.size() > 1)
                result.push_back(separator);
            result.append(component);
        }
        ++i;
    }
    return result;
#endif
}

std::optional<SourceIdentity> capture_root_identity(std::u16string_view path) {
    if (path.empty())
        return std::nullopt;
    const auto root = native_locator(native_path(path), true, true);
    if (!root || root->path != path)
        return std::nullopt;
    return root->identity;
}

bool permits_occurrence(const std::vector<SourceRoot> &roots, const PredicateFilters &filters,
    const Occurrence &occurrence, uint32_t kind) {
    if ((kind != PLANB_SEARCH_KIND_FILE && kind != PLANB_SEARCH_KIND_DIRECTORY) ||
        (filters.kind && filters.kind != kind))
        return false;
    const auto found = std::ranges::find_if(roots, [&](const SourceRoot &source) {
        return source.root.info.root_id == occurrence.root_id &&
            source.root.info.generation == occurrence.generation;
    });
    if (found == roots.end() || !found->root.access_identity ||
        occurrence.absolute_path != absolute_child(found->root.absolute_path, occurrence.path))
        return false;
    if (!filters.under.empty()) {
        auto relative = occurrence.path;
        std::ranges::replace(relative, separator, u'/');
        if (relative != filters.under && (!relative.starts_with(filters.under) ||
                relative[filters.under.size()] != u'/'))
            return false;
    }
    if (capture_root_identity(found->root.absolute_path) != found->root.access_identity)
        return false;
    const auto actual = native_locator(native_path(occurrence.absolute_path), kind == PLANB_SEARCH_KIND_DIRECTORY, true);
    return actual && actual->path == occurrence.absolute_path && matches_identity(occurrence, *actual) &&
        (!filters.from || actual->modified_day >= *filters.from) &&
        (!filters.through || actual->modified_day <= *filters.through);
}

planb_search_query_options FilenameOptions::get() const noexcept {
    return {PLANB_SEARCH_QUERY_OPTIONS_V1_SIZE, flags,
        term.data(), term.size(), extension.data(), extension.size()};
}

void run_filename(const std::vector<SourceRoot> &roots, const FilenameOptions &options,
    uint32_t limit, Progressive::Writer &writer, bool typed_budget) {
    const auto query = options.get();
    const std::u16string term(options.term.begin(), options.term.end());
    const bool preserve_exact = !term.empty() && literal_filename_query(options.flags);
    std::set<std::pair<uint64_t, ffssw_entry_id>> exact_sent;
    uint32_t rank = 0;
    uint32_t examined = 0;
    bool overflow = false;
    for (const auto &source : roots) {
        const auto &root = source.root;
        if (root.info.skipped && !writer.error(root.info.root_id, status(PLANB_SEARCH_PARTIAL)))
            return;
        if (!walk_names(root, query, writer, [&](const ffssw_query *cursor, ffssw_entry_id id) {
                if ((!typed_budget && rank == limit) ||
                    (typed_budget && examined++ == typed_filename_scan_max)) {
                    overflow = true;
                    return false;
                }
                Hit hit{};
                hit.rank = typed_budget ? rank + 1 : ++rank;
                const auto result = read_physical(root, cursor, id, hit);
                if (result.code != PLANB_SEARCH_OK)
                    return writer.error(root.info.root_id, result);
                if (typed_budget && rank == limit) {
                    if (!writer.permits(hit))
                        return true;
                    overflow = true;
                    return false;
                }
                const bool exact = preserve_exact && exact_filename_match(hit.basename, term, options.flags);
                bool admitted = false;
                if (!writer.send(std::move(hit), &admitted))
                    return false;
                if (typed_budget && admitted)
                    ++rank;
                if (exact && (admitted || !typed_budget))
                    exact_sent.emplace(root.info.root_id, id);
                return true;
            }))
            break;
    }
    if (!overflow || writer.cancelled())
        return;
    writer.limited();
    if (!preserve_exact)
        return;

    // The ordinary stream can be limited before a late exact basename. Scan
    // the same pinned query for additional exact hits, with a separate cap.
    examined = 0;
    const auto exact_max = rank + limit;
    for (const auto &source : roots) {
        const auto &root = source.root;
        if (!walk_names(root, query, writer, [&](const ffssw_query *cursor, ffssw_entry_id id) {
                if (rank == exact_max || (typed_budget && examined++ == typed_filename_scan_max))
                    return false;
                if (exact_sent.contains({root.info.root_id, id}))
                    return true;
                Hit hit{};
                auto result = read_text(ffssw_name_copy, cursor, id, hit.basename);
                if (result.code != PLANB_SEARCH_OK)
                    return writer.error(root.info.root_id, result);
                if (!exact_filename_match(hit.basename, term, options.flags))
                    return true;
                hit.rank = typed_budget ? rank + 1 : ++rank;
                result = read_physical(root, cursor, id, hit);
                if (result.code != PLANB_SEARCH_OK)
                    return writer.error(root.info.root_id, result);
                bool admitted = false;
                if (!writer.send(std::move(hit), &admitted))
                    return false;
                if (typed_budget && admitted)
                    ++rank;
                return true;
            }))
            break;
    }
}

void run_content(const std::vector<SourceRoot> &roots, const ContentOptions &options,
    uint32_t limit, Progressive::Writer &writer, const FilenameOptions *filters, bool typed_budget) {
#ifndef _WIN32
    (void)filters;
#endif
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::chrono::milliseconds(options.timeout_ms);
    const auto cancelled = [](void *context) -> int {
        return static_cast<Progressive::Writer *>(context)->cancelled();
    };
    uint32_t rank = 0;
    uint32_t examined = 0;
    for (const auto &source : roots) {
        if (writer.cancelled())
            return;
        if (!source.content)
            continue;
        const auto &root = source.root;
        uint32_t offset = 0;
        for (;;) {
            if (rank == limit || (typed_budget && examined == typed_content_scan_max)) {
                writer.limited();
                return;
            }
            const auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now()).count();
            if (left <= 0) {
                static_cast<void>(writer.error(root.info.root_id, status(PLANB_SEARCH_TIMED_OUT)));
                return;
            }
            const planb_search_content_run run{PLANB_SEARCH_CONTENT_RUN_V1_SIZE,
                static_cast<uint32_t>(left), cancelled, &writer};
            const planb_search_content_query_options query{PLANB_SEARCH_CONTENT_QUERY_OPTIONS_V1_SIZE,
                options.mode, options.term.data(), options.term.size(), offset,
                std::min(typed_budget ? typed_content_scan_max - examined : limit - rank, page_size),
                options.location_kind, 0};
            planb_search_content_results *raw = nullptr;
            const auto result = planb_search_content_query(source.content, &query, &run, &raw);
            const std::unique_ptr<planb_search_content_results, decltype(&planb_search_content_results_release)>
                page(raw, planb_search_content_results_release);
            if (result.code != PLANB_SEARCH_OK) {
                if (writer.cancelled() || !writer.error(root.info.root_id, result))
                    return;
                break;
            }
            int more = 0;
            const auto count = planb_search_content_results_count(page.get(), &more);
            for (size_t i = 0; i < count; ++i) {
                if (rank == limit) {
                    writer.limited();
                    return;
                }
                if (typed_budget)
                    ++examined;
                else
                    ++rank;
#ifdef _WIN32
                planb_search_content_hit row{};
                row.size = PLANB_SEARCH_CONTENT_HIT_V1_SIZE;
                auto read = planb_search_content_results_hit(page.get(), i, &row);
                Hit hit{};
                hit.rank = typed_budget ? rank + 1 : rank;
                if (read.code == PLANB_SEARCH_OK)
                    read = resolve_content(root, row, filters, writer, hit);
                if (writer.cancelled())
                    return;
                if (read.code != PLANB_SEARCH_OK) {
                    if (!writer.error(root.info.root_id, read))
                        return;
                } else if (hit.content) {
                    bool admitted = false;
                    if (!writer.send(std::move(hit), &admitted))
                        return;
                    if (admitted && typed_budget)
                        ++rank;
                }
#endif
            }
            if (!more)
                break;
            offset += static_cast<uint32_t>(count);
        }
    }
}

void run_semantic(const std::vector<SourceRoot> &roots, const FilenameOptions &filters,
    const planb_search_semantic *semantic, std::string_view text, uint32_t limit,
    const planb_llm_cancel *cancel, Progressive::Writer &writer, const Progressive::Ranker &joint) {
    if (filters.flags & PLANB_SEARCH_QUERY_DIRECTORIES_ONLY)
        return;
    const auto stop = llm::detail::stop_token(cancel);
    planb_search_semantic_results *raw = nullptr;
    planb_search_status query{};
    {
        planb_llm_cancel work;
        const std::stop_callback forward(stop, [&] { planb_llm_cancel_request(&work); });
        const Progressive::Writer::Interrupt interrupt(writer,
            [](void *p) noexcept { planb_llm_cancel_request(static_cast<planb_llm_cancel *>(p)); }, &work);
        const auto retrieve = joint ? planb::semantic::query_int8 : planb_search_semantic_query;
        query = retrieve(semantic, {text.data(), text.size()},
            PLANB_SEARCH_SEMANTIC_RESULT_MAX, &work, &raw);
    }
    const std::shared_ptr<planb_search_semantic_results> results(raw, planb_search_semantic_results_release);
    if (writer.cancelled())
        return;
    if (query.code != PLANB_SEARCH_OK) {
        static_cast<void>(writer.error(0, query));
        return;
    }
    std::set<std::pair<std::string, std::string>> seen;
    struct Staged {
        std::vector<Hit> occurrences;
    };
    std::vector<Staged> staged;
    uint32_t rank = 0;
    const auto count = planb_search_semantic_results_count(results.get());
    for (size_t i = 0; i < count && !writer.cancelled(); ++i) {
        if (stop.stop_requested()) {
            static_cast<void>(writer.error(0, status(PLANB_SEARCH_CANCELLED)));
            return;
        }
        planb_search_semantic_hit row{sizeof(row)};
        const auto read = planb_search_semantic_results_hit(results.get(), i, &row);
        if (read.code == PLANB_SEARCH_ACCESS_DENIED)
            continue;
        if (read.code != PLANB_SEARCH_OK) {
            static_cast<void>(writer.error(0, read));
            return;
        }
        const std::string path(row.source.path.data, row.source.path.bytes);
        const std::string member(row.source.member.data, row.source.member.bytes);
        if (!seen.emplace(path, member).second)
            continue;
        const fs::path native(std::u8string(path.begin(), path.end()));
        const auto locator = native_locator(native.lexically_normal(), false);
        if (!locator)
            continue;
        bool admitted = false;
        Staged row_group;
        for (const auto &source : roots) {
            Hit hit{};
            hit.rank = rank + 1;
            const auto resolved = resolve_physical(source.root, *locator, &filters, writer, hit);
            if (writer.cancelled())
                return;
            if (resolved.code != PLANB_SEARCH_OK) {
                if (!writer.error(source.root.info.root_id, resolved))
                    return;
                continue;
            }
            if (!hit.occurrence.root_id)
                continue;
            if (rank == limit) {
                writer.limited();
                break;
            }
            hit.semantic = SemanticMatch{path, member,
                {row.source.revision.data, row.source.revision.bytes},
                {row.passage.data, row.passage.bytes}, row.start_byte, row.similarity,
                [results, i] {
                    planb_search_semantic_hit current{sizeof(current)};
                    return planb_search_semantic_results_hit(results.get(), i, &current).code == PLANB_SEARCH_OK;
                }};
            if (!writer.permits(hit))
                continue;
            admitted = true;
            if (joint)
                row_group.occurrences.push_back(std::move(hit));
            else if (!writer.send(std::move(hit)))
                return;
        }
        if (rank == limit)
            break;
        if (!row_group.occurrences.empty())
            staged.push_back(std::move(row_group));
        if (admitted)
            ++rank;
    }
    if (count == PLANB_SEARCH_SEMANTIC_RESULT_MAX)
        writer.limited();
    if (!joint || writer.cancelled())
        return;
    if (staged.empty()) {
        writer.scored(0, status(PLANB_SEARCH_OK));
        return;
    }
    if (stop.stop_requested()) {
        writer.scored(0, status(PLANB_SEARCH_CANCELLED));
        return;
    }
    std::vector<std::string> passages;
    passages.reserve(staged.size());
    for (const auto &group : staged)
        passages.push_back(group.occurrences.front().semantic->passage);
    std::vector<float> logits;
    auto result = joint(passages, logits, writer);
    if (writer.cancelled())
        return;
    if (stop.stop_requested())
        result = status(PLANB_SEARCH_CANCELLED, PLANB_SEARCH_DOMAIN_LLM, PLANB_LLM_CANCELLED);
    if (result.code == PLANB_SEARCH_OK && logits.size() != staged.size())
        result = status(PLANB_SEARCH_INTERNAL_ERROR);
    if (result.code != PLANB_SEARCH_OK) {
        writer.scored(0, result);
        static_cast<void>(writer.error(0, result));
        return;
    }
    writer.scored(static_cast<uint32_t>(staged.size()), status(PLANB_SEARCH_OK));
    std::vector<size_t> ordered(staged.size());
    std::iota(ordered.begin(), ordered.end(), 0);
    std::stable_sort(ordered.begin(), ordered.end(), [&](size_t a, size_t b) {
        return logits[a] > logits[b];
    });
    for (size_t slot = 0; slot < ordered.size(); ++slot) {
        auto &group = staged[ordered[slot]];
        for (auto &hit : group.occurrences) {
            hit.rank = static_cast<uint32_t>(slot + 1);
            if (!writer.send(std::move(hit)))
                return;
        }
    }
}

} // namespace planb::hybrid
