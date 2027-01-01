// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "picker.hpp"
#include "../wire.hpp"

#include <SDL3/SDL.h>

#include <mutex>
#include <utility>

namespace planb::app::desktop {
namespace {

struct DialogState {
    mutable std::mutex mutex;
    bool pending = false;
    std::optional<FolderChoice> choice;
};

void SDLCALL chosen(void* userdata, const char* const* paths, int) {
    const std::unique_ptr<std::shared_ptr<DialogState>> owner(
        static_cast<std::shared_ptr<DialogState>*>(userdata));
    auto& state = **owner;
    const std::lock_guard lock(state.mutex);
    state.pending = false;
    try {
        if (!paths) {
            state.choice = FolderChoice{{}, "The folder picker could not open. Try again."};
        } else if (*paths) {
            state.choice = FolderChoice{native_path(*paths), {}};
        }
    } catch (const std::exception&) {
        state.choice = FolderChoice{{}, "The selected folder path could not be read."};
    }
}

class NativeFolderPicker final : public FolderPicker {
public:
    void open(SDL_Window* window) override {
        auto context = std::make_unique<std::shared_ptr<DialogState>>(state_);
        {
            const std::lock_guard lock(state_->mutex);
            if (state_->pending)
                return;
            state_->choice.reset();
            state_->pending = true;
        }
        // SDL dispatches to the platform's native folder dialog. Its callback
        // can arrive on another thread, including during window teardown.
        SDL_ShowOpenFolderDialog(chosen, context.release(), window, nullptr, false);
    }

    bool pending() const override {
        const std::lock_guard lock(state_->mutex);
        return state_->pending;
    }

    std::optional<FolderChoice> take() override {
        const std::lock_guard lock(state_->mutex);
        return std::exchange(state_->choice, std::nullopt);
    }

private:
    std::shared_ptr<DialogState> state_ = std::make_shared<DialogState>();
};

} // namespace

std::unique_ptr<FolderPicker> system_folder_picker() {
    return std::make_unique<NativeFolderPicker>();
}

} // namespace planb::app::desktop
