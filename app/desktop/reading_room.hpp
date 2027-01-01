// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "../gui/theme.hpp"

namespace planb::app::desktop {

inline constexpr gui::ThemeSpec reading_room{
    .brand = {.canvas = gui::rgb(0xfcfcf8), .surface = gui::rgb(0xeaf0ec), .text = gui::rgb(0x172d32),
        .accent = gui::rgb(0x126454), .raised = gui::rgb(0xfcfcf8), .border = gui::rgb(0x859e96),
        .textSecondary = gui::rgb(0x415a5f), .success = gui::rgb(0x126454),
        .warning = gui::rgb(0x78440c), .error = gui::rgb(0x9a302d)},
    .type = {.caption = 13, .body = 15, .label = 15, .heading = 19, .title = 21, .monospace = 14},
    .chrome = gui::rgb(0x102f38),
    .chrome_border = gui::rgb(0x365660),
    .chrome_text = gui::rgb(0xf4f8f6),
    .chrome_mark = gui::rgb(0xb9e8d9),
    .divider = gui::rgb(0xd5ded9),
    .selected = gui::rgb(0xd8eee6),
    .selected_border = gui::rgb(0x80afa1),
    .selected_mark = gui::rgb(0xc4e4d7),
    .control_hover = gui::rgb(0xf0f6f1),
    .control_pressed = gui::rgb(0xc0e1d3),
    .row_hover = gui::rgb(0xecf5ee),
    .text_selection = gui::rgb(0xbde2d1),
};

} // namespace planb::app::desktop
