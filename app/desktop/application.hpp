// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "picker.hpp"
#include "search.hpp"

namespace planb::app::desktop {

struct WindowOptions {
    int width = 1120;
    int height = 760;
    float font_scale = 1;
    std::filesystem::path private_base;
};

class Application {
public:
    explicit Application(WindowOptions options = {},
        std::unique_ptr<FolderPicker> picker = system_folder_picker(), FileLauncher launcher = system_launcher(),
        std::function<void(SearchView&)> presentation = {});
    ~Application();

    bool frame(const std::filesystem::path& capture = {});
    [[nodiscard]] uint32_t window_id() const;
    [[nodiscard]] SearchView search_view() const;
    [[nodiscard]] std::string selected_path() const;
    [[nodiscard]] bool search_focused() const;
    [[nodiscard]] size_t rendered_rows() const;
    [[nodiscard]] std::string action_status() const;

private:
    struct Impl;
    std::unique_ptr<Impl> app_;
};

int run();

} // namespace planb::app::desktop
