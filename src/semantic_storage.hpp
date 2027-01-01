// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <filesystem>
#include <string>

namespace planb::semantic {

bool readable_source(const std::filesystem::path &path);

enum class StorageMode { create_or_open, existing };

class PrivateStorage {
public:
    explicit PrivateStorage(std::filesystem::path directory, StorageMode mode = StorageMode::create_or_open,
                            std::string stem = "passages");
    ~PrivateStorage();
    PrivateStorage(const PrivateStorage &) = delete;
    PrivateStorage &operator=(const PrivateStorage &) = delete;

    [[nodiscard]] std::filesystem::path active() const;
    [[nodiscard]] std::filesystem::path pending() const;
    void discard_pending();
    void commit();
    void purge();

private:
    std::filesystem::path directory_;
    std::string stem_;
#ifdef _WIN32
    void *lock_ = nullptr;
#else
    int lock_ = -1;
#endif
};

} // namespace planb::semantic
