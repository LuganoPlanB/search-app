// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "progress.hpp"

#include <imkit/patterns.h>

#include <algorithm>

namespace planb::gui {
namespace {

imkit::ProgressStatus progress_status(ProgressState value) {
    switch (value) {
        case ProgressState::queued: return imkit::ProgressStatus::Queued;
        case ProgressState::running: return imkit::ProgressStatus::Running;
        case ProgressState::paused: return imkit::ProgressStatus::Paused;
        case ProgressState::complete: return imkit::ProgressStatus::Succeeded;
        case ProgressState::failed: return imkit::ProgressStatus::Failed;
        case ProgressState::cancelled: return imkit::ProgressStatus::Cancelled;
    }
    return imkit::ProgressStatus::Queued;
}

} // namespace

void draw_progress(const char* id, const ProgressView& view, ProgressPresentation presentation,
    imkit::ComponentOptions options) {
    float fraction = -1;
    if (view.count && view.count->total > 0) {
        const auto whole = view.count->total;
        fraction = static_cast<float>(static_cast<double>(std::min(view.count->completed, whole)) / whole);
    }
    const auto status = progress_status(view.state);
    if (presentation == ProgressPresentation::rail) {
        imkit::ProgressTrack(id, fraction, status, options);
    } else {
        imkit::ProgressTrack(id, {.fraction = fraction, .status = status, .label = view.label,
            .supplemental = view.detail, .valueText = view.value}, options);
    }
}

} // namespace planb::gui
