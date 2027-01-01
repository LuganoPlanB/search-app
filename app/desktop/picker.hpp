// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>

struct SDL_Window;

namespace planb::app::desktop {

struct FolderChoice {
    std::filesystem::path folder;
    std::string error;
};

class FolderPicker {
public:
    virtual ~FolderPicker() = default;
    virtual void open(SDL_Window* window) = 0;
    virtual bool pending() const = 0;
    virtual std::optional<FolderChoice> take() = 0;
};

std::unique_ptr<FolderPicker> system_folder_picker();

} // namespace planb::app::desktop
