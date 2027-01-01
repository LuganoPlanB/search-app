// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "wire.hpp"

#include <planb/semantic.h>

#include <fstream>
#include <iterator>
#include <memory>
#include <optional>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace planb::app {

inline std::string_view search_view(planb_search_utf8_view text) {
    return text.data ? std::string_view(text.data, text.bytes) : std::string_view{};
}

inline bool same_part(const fs::path& left, const fs::path& right) {
#ifdef _WIN32
    // A drive's root directory can be spelled with either separator.
    const auto separator = [](const fs::path& part) {
        return part.native() == L"/" || part.native() == L"\\";
    };
    return (separator(left) && separator(right)) ||
        CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
#else
    return left == right;
#endif
}

inline bool inside(const fs::path& base, const fs::path& path) {
    if (base.empty())
        return false;
    auto it = path.begin();
    for (const auto& part : base) {
        if (it == path.end() || !same_part(part, *it))
            return false;
        ++it;
    }
    return true;
}

struct Document {
    std::string path;
    std::string revision;
    std::string text;
};

inline std::string stamp(const fs::path& path) {
    const auto time = fs::last_write_time(path).time_since_epoch().count();
    return std::to_string(time) + ":" + std::to_string(fs::file_size(path));
}

inline bool supported_text(fs::path path) {
    auto suffix = utf8(path.extension());
    for (auto& ch : suffix)
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch + ('a' - 'A'));
    return suffix == ".txt" || suffix == ".md";
}

// Apply the managed content policy both when collecting text and when
// admitting an existing passage. Only descendants of the selected root
// are subject to the dot-name and hidden/system exclusions.
class DocumentAccess {
#ifdef _WIN32
    using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
    std::vector<Handle> guards;

    bool hold(const fs::path& path, bool directory, bool descendant) {
        const auto raw = CreateFileW(path.c_str(), directory ? FILE_READ_ATTRIBUTES : GENERIC_READ,
            FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT |
            (directory ? FILE_FLAG_BACKUP_SEMANTICS : FILE_ATTRIBUTE_NORMAL), nullptr);
        if (raw == INVALID_HANDLE_VALUE)
            return false;
        Handle handle(raw, CloseHandle);
        FILE_BASIC_INFO info{};
        if (GetFileType(raw) != FILE_TYPE_DISK ||
            !GetFileInformationByHandleEx(raw, FileBasicInfo, &info, sizeof(info)) ||
            (info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            bool(info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != directory ||
            (descendant && (info.FileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))))
            return false;
        guards.push_back(std::move(handle));
        return true;
    }
#endif
public:
    bool admit(const fs::path& root, const fs::path& path) {
        if (!inside(root, path) || inside(path, root))
            return false;
#ifdef _WIN32
        auto prefix = path.root_path();
        const auto drive = path.root_name().native();
        if (!path.is_absolute() || drive.size() != 2 || drive[1] != L':')
            return false;
        const auto type = GetDriveTypeW(prefix.c_str());
        if (type == DRIVE_UNKNOWN || type == DRIVE_NO_ROOT_DIR || type == DRIVE_REMOTE ||
            !hold(prefix, true, false))
            return false;
#endif
        const auto selected = root.relative_path();
        auto parent = selected.begin();
        const auto parts = path.relative_path();
        for (auto part = parts.begin(); part != parts.end(); ++part) {
            const bool descendant = parent == selected.end();
            const auto& name = part->native();
            if (name.empty() || (descendant && name.front() == '.'))
                return false;
#ifdef _WIN32
            if (name.back() == L'.' || name.back() == L' ' ||
                name.find_first_of(L"\\/:\"<>|?*") != name.npos)
                return false;
            for (const auto ch : name)
                if (ch < 32)
                    return false;
            prefix /= *part;
            if (!hold(prefix, std::next(part) != parts.end(), descendant))
                return false;
#endif
            if (!descendant)
                ++parent;
        }
        return true;
    }
};

inline std::optional<Document> read_document(const fs::path& root, const fs::path& path) {
    DocumentAccess access;
    if (!access.admit(root, path))
        return std::nullopt;
    std::error_code error;
    const auto canonical = fs::canonical(path, error);
    if (error || !inside(root, canonical) || !fs::is_regular_file(canonical) ||
        !inside(canonical, path) || !inside(path, canonical))
        return std::nullopt;
    const auto before = stamp(canonical);
    const auto size = fs::file_size(canonical);
    if (!size || size > PLANB_SEARCH_SEMANTIC_TEXT_MAX)
        return std::nullopt;
    std::ifstream input(canonical, std::ios::binary);
    std::string text(static_cast<size_t>(size) + 1, '\0');
    input.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (input.bad() || !input.eof() || input.gcount() != static_cast<std::streamsize>(size) ||
        before != stamp(canonical))
        return std::nullopt;
    text.resize(static_cast<size_t>(input.gcount()));
    if (text.empty() || !valid_utf8(text))
        return std::nullopt;
    // Include a stable content fingerprint so same-size edits with retained
    // timestamps are visible on ordinary refreshes and stale hits are hidden.
    uint64_t fingerprint = 14695981039346656037ull;
    for (const unsigned char byte : text) {
        fingerprint ^= byte;
        fingerprint *= 1099511628211ull;
    }
    return Document{utf8(canonical), before + ":" + std::to_string(fingerprint), std::move(text)};
}

inline int semantic_access(void* context, const planb_search_semantic_source* source) noexcept {
    try {
        const auto& root = *static_cast<const fs::path*>(context);
        const auto path = native_path(search_view(source->path));
        if (source->member.bytes || !supported_text(path))
            return 0;
        const auto document = read_document(root, path);
        return document && document->revision == search_view(source->revision);
    } catch (...) {
        return 0;
    }
}

} // namespace planb::app
