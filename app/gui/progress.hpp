// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <imgui.h>
#include <imkit/components.h>

#include <cstdint>
#include <optional>

namespace planb::gui {

enum class ProgressState { queued, running, paused, complete, failed, cancelled };
enum class ProgressPresentation { rail, labeled };

struct ProgressCount {
    uint64_t completed;
    uint64_t total;
};

struct ProgressView {
    ProgressState state = ProgressState::queued;
    const char* label = "";
    const char* detail = "";
    const char* value = "";
    std::optional<ProgressCount> count;
};

// Host provides units, labels and operation state. The view borrows them for
// this call (or through semantic publication when that is requested).
void draw_progress(const char* id, const ProgressView& view, ProgressPresentation presentation,
    imkit::ComponentOptions options = {});

} // namespace planb::gui
