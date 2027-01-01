// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "theme.hpp"

namespace planb::gui {

imkit::Theme make_theme(const ThemeSpec& spec, imkit::FontSet fonts) {
    auto theme = imkit::MakeBrandTheme(spec.brand);
    theme.fonts = fonts;
    theme.typography = spec.type;
    theme.radius.control = 6;
    theme.stroke.border = 1;
    theme.semantic.control.rest = spec.brand.canvas;
    theme.semantic.control.hover = spec.control_hover;
    theme.semantic.control.pressed = spec.control_pressed;
    theme.semantic.control.selected = spec.selected;
    imkit::ResolveTheme(theme);
    return theme;
}

void apply_theme(const ThemeSpec& spec, const imkit::Theme& theme, float scale) {
    imkit::ApplyTheme(theme, scale);
    auto& style = ImGui::GetStyle();
    style.FontSizeBase = theme.typography.body;
    style.FontScaleMain = scale;
    style.FontScaleDpi = 1;
    // Keep borders and the small layout gutters stable when resizing the text.
    style.FramePadding = {12, 6 + 2 * scale};
    style.FrameRounding = theme.radius.control;
    style.FrameBorderSize = theme.stroke.border;
    style.ItemSpacing = {9, 8};
    style.WindowPadding = {0, 0};
    style.WindowBorderSize = 0;
    style.WindowRounding = 0;
    style.ChildRounding = 0;
    style.ChildBorderSize = 0;
    style.AntiAliasedLinesUseTex = false;
    style.Colors[ImGuiCol_FrameBgActive] = theme.semantic.canvas;
    style.Colors[ImGuiCol_Button] = theme.semantic.canvas;
    style.Colors[ImGuiCol_Header] = theme.semantic.control.selected;
    style.Colors[ImGuiCol_HeaderHovered] = spec.row_hover;
    style.Colors[ImGuiCol_HeaderActive] = theme.semantic.control.selected;
    style.Colors[ImGuiCol_PopupBg] = theme.semantic.overlay;
    style.Colors[ImGuiCol_ChildBg] = theme.semantic.canvas;
    style.Colors[ImGuiCol_TextSelectedBg] = spec.text_selection;
}

} // namespace planb::gui
