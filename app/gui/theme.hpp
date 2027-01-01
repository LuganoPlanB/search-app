// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <imgui.h>
#include <imkit/theme.h>

namespace planb::gui {

constexpr ImVec4 rgb(unsigned hex) {
    return {float((hex >> 16) & 255) / 255, float((hex >> 8) & 255) / 255,
        float(hex & 255) / 255, 1};
}

struct ThemeSpec {
    imkit::BrandPalette brand;
    imkit::Typography type;
    ImVec4 chrome;
    ImVec4 chrome_border;
    ImVec4 chrome_text;
    ImVec4 chrome_mark;
    ImVec4 divider;
    ImVec4 selected;
    ImVec4 selected_border;
    ImVec4 selected_mark;
    ImVec4 control_hover;
    ImVec4 control_pressed;
    ImVec4 row_hover;
    ImVec4 text_selection;
};

imkit::Theme make_theme(const ThemeSpec& spec, imkit::FontSet fonts = {});
void apply_theme(const ThemeSpec& spec, const imkit::Theme& theme, float scale);

} // namespace planb::gui
