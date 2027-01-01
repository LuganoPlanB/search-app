// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "search.hpp"

#include <imgui.h>
#include <imkit/components.h>

namespace planb::app::desktop {

struct FilterEditor {
    std::string request;
    std::array<std::string, 5> values;
    std::string message;
    std::string summary;
    bool busy = false;
    bool saw_request = false;
    bool focus_extension = false;
    void show(const FilterPreview& proposal);
    [[nodiscard]] std::vector<Condition> conditions() const;
};

bool draw_filters(FilterEditor& editor, const imkit::Theme& theme);
void draw_settings(LocalSettings& draft, const LocalReport& report, std::string_view message,
    float& font_scale, const imkit::Theme& theme);
void draw_preview(const Match& match, const SearchView& view, std::string_view message, const imkit::Theme& theme);

} // namespace planb::app::desktop
