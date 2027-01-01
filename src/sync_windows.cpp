// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "content.hpp"

#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <libffssw.h>

#include <array>
#include <chrono>
#include <fstream>
#include <set>

namespace planb::content {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
constexpr auto state_file = L"planb-index-state.bin";
constexpr auto managed_marker = L"planb-index-managed";

planb_search_status fs_error(DWORD error = GetLastError()) {
    const auto code = error == ERROR_ACCESS_DENIED ? PLANB_SEARCH_ACCESS_DENIED : PLANB_SEARCH_IO_ERROR;
    return status(code, PLANB_SEARCH_DOMAIN_WIN32, static_cast<int32_t>(error));
}

planb_search_status inventory_error(ffssw_status error) {
    planb_search_code code = PLANB_SEARCH_IO_ERROR;
    switch (error) {
    case FFSSW_CANCELLED: code = PLANB_SEARCH_CANCELLED; break;
    case FFSSW_OUT_OF_MEMORY: code = PLANB_SEARCH_OUT_OF_MEMORY; break;
    case FFSSW_ACCESS_DENIED: code = PLANB_SEARCH_ACCESS_DENIED; break;
    case FFSSW_INVALID_ARGUMENT: code = PLANB_SEARCH_INVALID_ARGUMENT; break;
    default: break;
    }
    return status(code, PLANB_SEARCH_DOMAIN_FFSSW, error);
}

bool local_path(const fs::path &path) {
    const auto drive = path.root_name().native();
    return path.is_absolute() && drive.size() == 2 && drive[1] == L':' &&
        ((drive[0] >= L'A' && drive[0] <= L'Z') || (drive[0] >= L'a' && drive[0] <= L'z'));
}

Handle open_source(const fs::path &path, bool directory, FILE_BASIC_INFO &info) {
    auto raw = CreateFileW(path.c_str(), directory ? FILE_READ_ATTRIBUTES : GENERIC_READ,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT |
        (directory ? FILE_FLAG_BACKUP_SEMANTICS : FILE_ATTRIBUTE_NORMAL), nullptr);
    if (raw == INVALID_HANDLE_VALUE)
        return {};
    Handle handle(raw);
    if (GetFileType(raw) != FILE_TYPE_DISK ||
        !GetFileInformationByHandleEx(raw, FileBasicInfo, &info, sizeof(info)))
        return {};
    if ((info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        bool(info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != directory) {
        handle.reset();
        SetLastError(ERROR_INVALID_NAME);
        return {};
    }
    return handle;
}

bool read_identity(HANDLE handle, FileIdentity &identity) {
    FILE_ID_INFO id{};
    if (!GetFileInformationByHandleEx(handle, FileIdInfo, &id, sizeof(id)))
        return false;
    identity[0] = id.VolumeSerialNumber;
    std::memcpy(identity.data() + 1, id.FileId.Identifier, sizeof(id.FileId.Identifier));
    return true;
}

using Guards = std::vector<Handle>;

Guards hold_root(const fs::path &path, FileIdentity &identity) {
    if (!local_path(path)) {
        SetLastError(ERROR_INVALID_NAME);
        return {};
    }
    FILE_BASIC_INFO info{};
    auto prefix = path.root_path();
    Guards guards;
    auto drive = open_source(prefix, true, info);
    if (!drive)
        return {};
    guards.push_back(std::move(drive));
    for (const auto &part : path.relative_path()) {
        if (!valid_source_part(part.u16string())) {
            SetLastError(ERROR_INVALID_NAME);
            return {};
        }
        prefix /= part;
        auto handle = open_source(prefix, true, info);
        if (!handle)
            return {};
        guards.push_back(std::move(handle));
    }
    if (!read_identity(guards.back().get(), identity))
        return {};
    return guards;
}

enum class Admission { available, excluded, unavailable };

// Keep every ancestor and the source itself open through extraction. Holding
// these handles prevents their replacement between admission and Recoll open.
Admission hold_file(const fs::path &root, const fs::path &relative, Guards &guards, SourceVersion &version) {
    auto full = root;
    for (auto part = relative.begin(); part != relative.end(); ++part) {
        full /= *part;
        const bool directory = std::next(part) != relative.end();
        FILE_BASIC_INFO info{};
        auto handle = open_source(full, directory, info);
        if (!handle)
            return GetLastError() == ERROR_INVALID_NAME ? Admission::excluded : Admission::unavailable;
        if (info.FileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))
            return Admission::excluded;
        if (!directory) {
            FILE_STANDARD_INFO standard{};
            if (!read_identity(handle.get(), version.identity) ||
                !GetFileInformationByHandleEx(handle.get(), FileStandardInfo, &standard, sizeof(standard)))
                return Admission::unavailable;
            version.size = standard.EndOfFile.QuadPart;
            version.written = info.LastWriteTime.QuadPart;
            version.changed = info.ChangeTime.QuadPart;
        }
        guards.push_back(std::move(handle));
    }
    return Admission::available;
}

planb_search_status save_state(const planb_search_content &content, const SyncState &state) {
    const auto temp = content.profile / L"planb-index-state.tmp";
    const auto path = content.profile / state_file;
    if (!DeleteFileW(temp.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND)
        return fs_error();
    {
        std::ofstream output(temp, std::ios::binary);
        if (!write_sync_state(output, state))
            return status(PLANB_SEARCH_IO_ERROR);
        output.close();
        if (!output)
            return status(PLANB_SEARCH_IO_ERROR);
    }
    auto raw = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (raw == INVALID_HANDLE_VALUE)
        return fs_error();
    Handle file(raw);
    if (!FlushFileBuffers(file.get()))
        return fs_error();
    file.reset();
    if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return fs_error();
    return status(PLANB_SEARCH_OK);
}

bool managed_binding(const planb_search_content &content) {
    const auto path = content.profile / managed_marker;
    const auto attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND)
        return false;
    if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return true;
    throw fs::filesystem_error("invalid managed index binding", path, std::make_error_code(std::errc::io_error));
}

planb_search_status bind_profile(const planb_search_content &content) {
    if (managed_binding(content))
        return status(PLANB_SEARCH_OK);
    const auto path = content.profile / managed_marker;
    auto raw = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_FLAG_WRITE_THROUGH, nullptr);
    if (raw == INVALID_HANDLE_VALUE)
        return fs_error();
    const Handle marker(raw);
    return FlushFileBuffers(marker.get()) ? status(PLANB_SEARCH_OK) : fs_error();
}

struct Budget {
    Clock::time_point deadline;
    planb_search_content_run run;

    planb_search_status poll() {
        if (run.cancel && run.cancel(run.context))
            return status(PLANB_SEARCH_CANCELLED);
        const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
        if (remaining.count() <= 0)
            return status(PLANB_SEARCH_TIMED_OUT);
        run.timeout_ms = static_cast<uint32_t>(remaining.count());
        return status(PLANB_SEARCH_OK);
    }
};

int inventory_cancel(void *context) {
    return static_cast<Budget *>(context)->poll().code != PLANB_SEARCH_OK;
}

struct Work {
    std::u16string relative;
    SourceVersion version;
    bool validate_only = false;
};

void report_progress(const planb_search_content_sync_options &options, uint32_t phase) {
    if (options.progress)
        options.progress(phase, options.context);
}

struct FingerprintHash {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    ~FingerprintHash() {
        if (hash)
            BCryptDestroyHash(hash);
        if (algorithm)
            BCryptCloseAlgorithmProvider(algorithm, 0);
    }
};

planb_search_status fingerprint(HANDLE file, Budget &budget, IndexedSource &source,
                               planb_search_content_sync_info &out) {
    FingerprintHash context;
    if (BCryptOpenAlgorithmProvider(&context.algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0 ||
        BCryptCreateHash(context.algorithm, &context.hash, nullptr, 0, nullptr, 0, 0) < 0)
        return status(PLANB_SEARCH_INTERNAL_ERROR);
    uint64_t total = 0;
    bool started = false;
    std::array<unsigned char, 64 * 1024> block;
    for (;;) {
        const auto result = budget.poll();
        if (result.code != PLANB_SEARCH_OK)
            return result;
        DWORD bytes = 0;
        if (!ReadFile(file, block.data(), static_cast<DWORD>(block.size()), &bytes, nullptr))
            return fs_error();
        if (!started) {
            ++out.files_read;
            started = true;
        }
        out.bytes_read += bytes;
        total += bytes;
        if (!bytes)
            break;
        if (BCryptHashData(context.hash, block.data(), bytes, 0) < 0)
            return status(PLANB_SEARCH_INTERNAL_ERROR);
    }
    if (total != source.version.size)
        return status(PLANB_SEARCH_IO_ERROR);
    if (BCryptFinishHash(context.hash, source.fingerprint.data(),
            static_cast<ULONG>(source.fingerprint.size()), 0) < 0)
        return status(PLANB_SEARCH_INTERNAL_ERROR);
    return status(PLANB_SEARCH_OK);
}

planb_search_status apply_work(const planb_search_content &content, SyncState &state,
    const std::vector<Work> &work, bool remove, const planb_search_content_sync_options &options,
    Budget &budget, planb_search_content_sync_info &out) {
    const fs::path root(state.root);
    const auto pending = remove ? SourceState::pending_removal : SourceState::pending;
    const bool maintenance = (options.flags & PLANB_SEARCH_CONTENT_SYNC_MAINTENANCE) != 0;
    auto next = work.begin();
    while (next != work.end()) {
        auto result = budget.poll();
        if (result.code != PLANB_SEARCH_OK)
            return result;
        // Account for the quoted executable, profile, diagnostic path, and fixed options.
        const size_t overhead = content.bundle.native().size() + 2 * content.profile.native().size() + 160;
        size_t units = overhead;
        std::vector<fs::path> paths;
        std::vector<const Work *> items;
        std::vector<IndexedSource> prepared;
        Guards guards;
        while (next != work.end() && paths.size() < PLANB_SEARCH_CONTENT_BATCH_MAX) {
            const auto prior = state.sources.find(next->relative);
            const bool retry = prior != state.sources.end() && prior->second.state == pending &&
                prior->second.version == next->version;
            if (retry && !paths.empty())
                break;
            const auto attempts = retry && !maintenance ? prior->second.attempts : 0;
            if (attempts >= sync_attempt_limit && remove) {
                ++out.failed;
                ++next;
                continue;
            }
            const fs::path relative(next->relative);
            auto path = root / relative;
            const auto length = path.native().size() + 3;
            if (units + length >= 32767) {
                if (!paths.empty())
                    break;
                ++out.failed;
                ++next;
                continue;
            }
            IndexedSource source{next->version};
            source.state = pending;
            source.attempts = static_cast<uint8_t>(attempts + 1);
            if (!remove) {
                if (attempts >= sync_attempt_limit && !(out.recovery_flags & PLANB_SEARCH_CONTENT_SYNC_RECONCILED)) {
                    ++out.failed;
                    ++next;
                    continue;
                }
                SourceVersion current;
                Guards file_guards;
                if (hold_file(root, relative, file_guards, current) != Admission::available ||
                    current != next->version) {
                    ++out.failed;
                    ++next;
                    continue;
                }
                result = fingerprint(file_guards.back().get(), budget, source, out);
                if (result.code != PLANB_SEARCH_OK) {
                    if (result.code != PLANB_SEARCH_IO_ERROR && result.code != PLANB_SEARCH_ACCESS_DENIED)
                        return result;
                    ++out.failed;
                    ++next;
                    continue;
                }
                if (next->validate_only && prior->second.fingerprint == source.fingerprint) {
                    ++next;
                    continue;
                }
                if (retry && prior->second.fingerprint != source.fingerprint) {
                    source.attempts = 1;
                } else if (attempts >= sync_attempt_limit) {
                    ++out.failed;
                    ++next;
                    continue;
                }
                for (auto &guard : file_guards)
                    guards.push_back(std::move(guard));
            }
            units += length;
            paths.push_back(std::move(path));
            items.push_back(&*next++);
            prepared.push_back(source);
            if (retry)
                break;
        }
        if (paths.empty())
            continue;
        for (size_t i = 0; i < items.size(); ++i)
            state.sources[items[i]->relative] = prepared[i];
        result = save_state(content, state);
        if (result.code != PLANB_SEARCH_OK)
            return result;
        report_progress(options, PLANB_SEARCH_CONTENT_SYNC_BEFORE_PROVIDER);
        result = budget.poll();
        if (result.code != PLANB_SEARCH_OK)
            return result;
        if (!remove)
            out.submitted += paths.size();
        std::vector<bool> succeeded;
        result = apply_sync_batch(content, paths, remove, budget.run, succeeded);
        if (result.code != PLANB_SEARCH_OK) {
            out.failed += paths.size();
            if (result.code == PLANB_SEARCH_IO_ERROR || result.code == PLANB_SEARCH_ACCESS_DENIED ||
                result.code == PLANB_SEARCH_BUSY)
                continue;
            return result;
        }
        report_progress(options, PLANB_SEARCH_CONTENT_SYNC_AFTER_PROVIDER);
        for (size_t i = 0; i < items.size(); ++i) {
            const auto &path = items[i]->relative;
            if (!succeeded[i]) {
                ++out.failed;
            } else if (remove) {
                state.sources[path] = IndexedSource{items[i]->version, {}, SourceState::tombstone, 0};
                ++out.removed;
            } else {
                state.sources[path].state = SourceState::indexed;
                state.sources[path].attempts = 0;
            }
        }
        ++state.index_commits;
        result = save_state(content, state);
        if (result.code != PLANB_SEARCH_OK)
            return result;
        out.index_commits = state.index_commits;
        report_progress(options, PLANB_SEARCH_CONTENT_SYNC_AFTER_BATCH);
    }
    return status(PLANB_SEARCH_OK);
}

using Inventory = std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)>;
using Changes = std::unique_ptr<ffssw_change_cursor, decltype(&ffssw_changes_release)>;

planb_search_status cancelled_inventory(const Budget &budget) {
    return status(Clock::now() >= budget.deadline ? PLANB_SEARCH_TIMED_OUT : PLANB_SEARCH_CANCELLED);
}

ffssw_status open_folder(const fs::path &root, Budget &budget, Inventory &entries, ffssw_inventory_info &info) {
    const auto native = root.u16string();
    const std::vector<uint16_t> units(native.begin(), native.end());
    ffssw_index *index = nullptr;
    uint64_t skipped = 0;
    auto result = ffssw_open_folder(units.data(), units.size(), inventory_cancel, &budget, &index, &skipped);
    std::unique_ptr<ffssw_index, decltype(&ffssw_index_release)> source(index, ffssw_index_release);
    if (result != FFSSW_OK && result != FFSSW_PARTIAL)
        return result;
    ffssw_query *cursor = nullptr;
    result = ffssw_inventory_open(index, &info, &cursor);
    entries.reset(cursor);
    return result;
}

ffssw_status open_live(planb_search_content &content, const fs::path &root, Budget &budget,
    Inventory &entries, Changes &changes, ffssw_change_info &info) {
    auto result = FFSSW_OK;
    if (content.live_index) {
        result = ffssw_refresh(content.live_index.get(), inventory_cancel, &budget);
        if (result == FFSSW_REBUILD_REQUIRED)
            result = ffssw_rebuild(content.live_index.get(), inventory_cancel, &budget);
    } else {
        ffssw_index *index = nullptr;
        uint64_t skipped = 0;
        ffssw_volume_cursor position{};
        result = ffssw_open_volume(ffssw_root_drive_letter(root.native().front()), inventory_cancel,
            &budget, &index, &skipped, &position);
        content.live_index.reset(index);
    }
    if (result != FFSSW_OK && result != FFSSW_PARTIAL)
        return result;
    ffssw_query *cursor = nullptr;
    ffssw_change_cursor *hints = nullptr;
    result = ffssw_changes_open(content.live_index.get(), content.live_inventory.get(), inventory_cancel,
        &budget, &info, &cursor, &hints);
    entries.reset(cursor);
    changes.reset(hints);
    return result;
}

fs::path child_relative(const fs::path &root, const fs::path &absolute) {
    if (!path_within(root, absolute))
        return {};
    auto suffix = absolute.begin();
    for (auto part = root.begin(); part != root.end(); ++part)
        ++suffix;
    fs::path result;
    for (; suffix != absolute.end(); ++suffix)
        result /= *suffix;
    return result;
}

ffssw_status inventory_path(const ffssw_query *cursor, ffssw_entry_id id, std::vector<uint16_t> &buffer,
    const fs::path &root, bool live, std::u16string &relative) {
    size_t required = 0;
    auto result = ffssw_path_copy(cursor, id, buffer.data(), buffer.size(), &required);
    if (result == FFSSW_BUFFER_TOO_SMALL) {
        buffer.resize(required);
        result = ffssw_path_copy(cursor, id, buffer.data(), buffer.size(), &required);
    }
    if (result != FFSSW_OK)
        return result;
    relative.assign(buffer.begin(), buffer.begin() + required - 1);
    if (live) {
        if (!valid_relative_path(relative)) {
            relative.clear();
        } else {
            relative = child_relative(root, root.root_path() / fs::path(relative)).u16string();
        }
    }
    return FFSSW_OK;
}

planb_search_status collect_work(planb_search_content &content, const fs::path &root, const SyncState &state,
    const planb_search_content_sync_options &options, Budget &budget, planb_search_content_sync_info &out,
    Inventory &entries, JournalPosition &position, std::vector<Work> &upserts, std::vector<Work> &removals) {
    ffssw_inventory_info inventory{FFSSW_INVENTORY_INFO_V1_SIZE};
    ffssw_change_info transition{FFSSW_CHANGE_INFO_V1_SIZE};
    Changes changes(nullptr, ffssw_changes_release);
    const bool request_live = (options.flags & PLANB_SEARCH_CONTENT_SYNC_JOURNAL) != 0;
    auto result = request_live ? open_live(content, root, budget, entries, changes, transition) : FFSSW_UNSUPPORTED;
    if (result == FFSSW_CANCELLED)
        return cancelled_inventory(budget);
    if (result == FFSSW_OUT_OF_MEMORY)
        return inventory_error(result);
    const bool live = result == FFSSW_OK;
    if (live) {
        inventory = transition.inventory;
        position = {inventory.cursor.volume_serial, inventory.cursor.journal_id, inventory.cursor.next_usn};
        out.recovery_flags |= PLANB_SEARCH_CONTENT_SYNC_JOURNAL_SOURCE;
    } else {
        content.live_inventory.reset();
        content.live_index.reset();
        result = open_folder(root, budget, entries, inventory);
        if (result == FFSSW_CANCELLED)
            return cancelled_inventory(budget);
        if (result != FFSSW_OK)
            return inventory_error(result);
    }
    const bool gap = journal_discontinuity(state.journal, position) ||
        (live && (transition.flags & (FFSSW_CHANGES_GAP | FFSSW_CHANGES_UNCONFIRMED)));
    if (gap)
        out.recovery_flags |= PLANB_SEARCH_CONTENT_SYNC_JOURNAL_GAP;
    const bool periodic = state.processed_generation != 0 && (state.processed_generation + 1) % 32 == 0;
    const bool verify = (options.flags & PLANB_SEARCH_CONTENT_SYNC_MAINTENANCE) || periodic || gap ||
        (state.coverage == PLANB_SEARCH_CONTENT_COVERAGE_OFFLINE ||
         state.coverage == PLANB_SEARCH_CONTENT_COVERAGE_PARTIAL) ||
        (live && (transition.flags & FFSSW_CHANGES_VERIFY_CONTENT));
    if (verify)
        out.recovery_flags |= PLANB_SEARCH_CONTENT_SYNC_RECONCILED;
    const bool complete = inventory.skipped == 0 && (inventory.state == FFSSW_GENERATION_STATIC ||
        inventory.state == FFSSW_GENERATION_FRESH);
    out.coverage = complete ? PLANB_SEARCH_CONTENT_COVERAGE_COMPLETE : PLANB_SEARCH_CONTENT_COVERAGE_PARTIAL;
    std::set<std::u16string, std::less<>> observed;
    std::set<std::u16string, std::less<>> touched;
    std::array<ffssw_entry_id, PLANB_SEARCH_PAGE_MAX> ids{};
    std::vector<uint16_t> path;
    auto *cursor = entries.get();
    if (live && !verify) {
        std::array<ffssw_change, PLANB_SEARCH_PAGE_MAX> hints{};
        for (;;) {
            const auto check = budget.poll();
            if (check.code != PLANB_SEARCH_OK)
                return check;
            size_t count = 0;
            result = ffssw_changes_next(changes.get(), hints.data(), hints.size(), &count);
            if (result != FFSSW_OK)
                return inventory_error(result);
            if (count == 0)
                break;
            for (size_t i = 0; i < count; ++i) {
                if (!hints[i].after)
                    continue;
                std::u16string relative;
                result = inventory_path(cursor, hints[i].after, path, root, true, relative);
                if (result != FFSSW_OK)
                    return inventory_error(result);
                if (eligible_source(relative))
                    touched.insert(std::move(relative));
            }
        }
    }
    for (;;) {
        const auto check = budget.poll();
        if (check.code != PLANB_SEARCH_OK)
            return check;
        size_t count = 0;
        result = ffssw_query_next(cursor, ids.data(), ids.size(), &count);
        if (result != FFSSW_OK)
            return inventory_error(result);
        if (count == 0)
            break;
        for (size_t i = 0; i < count; ++i) {
            ffssw_inventory_entry entry{FFSSW_INVENTORY_ENTRY_V1_SIZE};
            result = ffssw_inventory_get_entry(cursor, ids[i], &entry);
            if (result != FFSSW_OK)
                return inventory_error(result);
            if (!(entry.flags & FFSSW_INVENTORY_REGULAR_FILE))
                continue;
            std::u16string relative;
            result = inventory_path(cursor, ids[i], path, root, live, relative);
            if (result != FFSSW_OK)
                return inventory_error(result);
            if (!eligible_source(relative))
                continue;
            const auto check_file = budget.poll();
            if (check_file.code != PLANB_SEARCH_OK)
                return check_file;
            ++out.inspected;
            Guards guards;
            SourceVersion version;
            const auto admission = hold_file(root, fs::path(relative), guards, version);
            if (admission == Admission::excluded)
                continue;
            observed.insert(relative);
            if (admission == Admission::unavailable) {
                ++out.failed;
                continue;
            }
            const auto previous = state.sources.find(relative);
            const bool unchanged = previous != state.sources.end() &&
                previous->second.state == SourceState::indexed && previous->second.version == version;
            if (!unchanged || verify || touched.contains(relative))
                upserts.push_back({std::move(relative), version, unchanged});
        }
    }
    if (complete) {
        for (const auto &[relative, source] : state.sources)
            if (source.state != SourceState::tombstone && !observed.contains(relative))
                removals.push_back({relative, source.version});
    }
    return status(PLANB_SEARCH_OK);
}

} // namespace

std::optional<SyncState> load_sync_state(const planb_search_content &content) {
    const bool managed = managed_binding(content);
    const auto path = content.profile / state_file;
    const auto attrs = GetFileAttributesW(path.c_str());
    if (!managed && attrs == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND)
        return std::nullopt;
    const auto invalid = [&] {
        return fs::filesystem_error("invalid managed index state", path, std::make_error_code(std::errc::io_error));
    };
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        throw invalid();
    std::ifstream input(path, std::ios::binary);
    auto state = read_sync_state(input);
    if (!state || !local_path(fs::path(state->root)))
        throw invalid();
    return state;
}

planb_search_status sync_windows(planb_search_content &content,
    const planb_search_content_sync_options &options, const planb_search_content_run &run,
    planb_search_content_sync_info &out) {
    Budget budget{Clock::now() + std::chrono::milliseconds(run.timeout_ms), run};
    fs::path root(std::wstring(options.root_path, options.root_path + options.root_path_units));
    root.make_preferred();
    if (root.has_relative_path() && !root.has_filename())
        root = root.parent_path();
    if (!local_path(root) || path_within(root, content.profile) || path_within(content.profile, root) ||
        path_within(root, content.bundle) || path_within(content.bundle, root))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);

    auto existing = load_sync_state(content);
    if (existing) {
        out.processed_generation = existing->processed_generation;
        out.index_commits = existing->index_commits;
        if (existing->root != root.u16string())
            return status(PLANB_SEARCH_INVALID_ARGUMENT);
    } else if (fs::exists(content.profile / L"xapiandb")) {
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    }
    FileIdentity identity{};
    const auto root_guards = hold_root(root, identity);
    if (root_guards.empty() && !existing)
        return fs_error();
    if (existing && (root_guards.empty() || existing->root_identity != identity)) {
        content.live_inventory.reset();
        content.live_index.reset();
        out.coverage = PLANB_SEARCH_CONTENT_COVERAGE_OFFLINE;
        if (existing->coverage != out.coverage) {
            existing->coverage = out.coverage;
            const auto saved = save_state(content, *existing);
            if (saved.code != PLANB_SEARCH_OK)
                return saved;
        }
        return status(PLANB_SEARCH_PARTIAL);
    }
    auto state = existing ? std::move(*existing) : SyncState{};
    state.root = root.u16string();
    state.root_identity = identity;
    if (!existing) {
        const auto result = save_state(content, state);
        if (result.code != PLANB_SEARCH_OK)
            return result;
    }
    auto result = bind_profile(content);
    if (result.code != PLANB_SEARCH_OK)
        return result;
    std::vector<Work> upserts, removals;
    Inventory entries(nullptr, ffssw_query_release);
    JournalPosition position;
    result = collect_work(content, root, state, options, budget, out, entries, position, upserts, removals);
    if (result.code != PLANB_SEARCH_OK)
        return result;
    if (state.coverage != out.coverage && out.coverage == PLANB_SEARCH_CONTENT_COVERAGE_PARTIAL) {
        state.coverage = out.coverage;
        result = save_state(content, state);
    }
    if (result.code == PLANB_SEARCH_OK)
        result = apply_work(content, state, removals, true, options, budget, out);
    if (result.code == PLANB_SEARCH_OK)
        result = apply_work(content, state, upserts, false, options, budget, out);
    if (result.code != PLANB_SEARCH_OK)
        return result;
    if (out.coverage != PLANB_SEARCH_CONTENT_COVERAGE_COMPLETE || out.failed)
        return status(PLANB_SEARCH_PARTIAL);
    if (options.flags & PLANB_SEARCH_CONTENT_SYNC_MAINTENANCE) {
        std::erase_if(state.sources, [](const auto &item) { return item.second.state == SourceState::tombstone; });
    }
    report_progress(options, PLANB_SEARCH_CONTENT_SYNC_BEFORE_GENERATION);
    result = budget.poll();
    if (result.code != PLANB_SEARCH_OK)
        return result;
    ++state.processed_generation;
    state.coverage = out.coverage;
    state.journal = position;
    result = save_state(content, state);
    if (result.code == PLANB_SEARCH_OK) {
        out.processed_generation = state.processed_generation;
        if (out.recovery_flags & PLANB_SEARCH_CONTENT_SYNC_JOURNAL_SOURCE)
            content.live_inventory = std::move(entries);
        report_progress(options, PLANB_SEARCH_CONTENT_SYNC_AFTER_GENERATION);
    }
    return result;
}

fs::path local_file_url_path(std::string_view url) {
    auto path_text = url.substr(7); // The parser already validated the file scheme and UTF-8.
    if (path_text.size() > 2 && path_text[0] == '/' && path_text[2] == ':')
        path_text.remove_prefix(1);
    auto path = fs::u8path(path_text.begin(), path_text.end()).make_preferred();
    return local_path(path) ? path : fs::path{};
}

bool sync_hit_visible(const SyncState &state, std::string_view url) {
    if (state.coverage == PLANB_SEARCH_CONTENT_COVERAGE_OFFLINE)
        return false;
    const fs::path root(state.root);
    const auto path = local_file_url_path(url);
    if (path.empty())
        return false;
    const auto relative = child_relative(root, path);
    const auto source = state.sources.find(relative.u16string());
    if (source == state.sources.end() || source->second.state != SourceState::indexed)
        return false;
    FileIdentity identity{};
    auto guards = hold_root(root, identity);
    SourceVersion current;
    return !guards.empty() && state.root_identity == identity &&
        hold_file(root, relative, guards, current) == Admission::available &&
        source->second.version == current;
}

} // namespace planb::content
