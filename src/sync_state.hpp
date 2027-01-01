// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <cstdint>
#include <iosfwd>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace planb::content {

using FileIdentity = std::array<uint64_t, 3>;
constexpr unsigned sync_attempt_limit = 3;

struct SourceVersion {
    FileIdentity identity{};
    uint64_t size = 0;
    uint64_t written = 0;
    uint64_t changed = 0;

    bool operator==(const SourceVersion &) const = default;
};

enum class SourceState : uint8_t { pending, indexed, tombstone, pending_removal };
struct IndexedSource {
    SourceVersion version;
    std::array<unsigned char, 32> fingerprint{};
    SourceState state = SourceState::pending;
    uint8_t attempts = 0;
};

struct JournalPosition {
    uint64_t volume = 0;
    uint64_t id = 0;
    int64_t next = 0;
};

struct SyncState {
    std::u16string root;
    FileIdentity root_identity{};
    uint64_t processed_generation = 0;
    uint64_t index_commits = 0;
    uint32_t coverage = 0;
    JournalPosition journal;
    std::map<std::u16string, IndexedSource, std::less<>> sources;
};

bool valid_source_part(std::u16string_view part);
bool valid_relative_path(std::u16string_view path);
bool eligible_source(std::u16string_view path);
bool journal_discontinuity(const JournalPosition &previous, const JournalPosition &current);
std::optional<SyncState> read_sync_state(std::istream &input);
bool write_sync_state(std::ostream &output, const SyncState &state);

} // namespace planb::content
