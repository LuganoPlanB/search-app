// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "../app/desktop/reading_room.hpp"
#include "../app/gui/progress.hpp"

#include <SDL3/SDL.h>
#include <backends/imgui_impl_sdl3.h>
#include <backends/imgui_impl_sdlrenderer3.h>

#include <array>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {

using namespace planb::gui;
using namespace imkit::accessibility;

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

struct Rendering {
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window{nullptr, SDL_DestroyWindow};
    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer{nullptr, SDL_DestroyRenderer};
    bool input = false;
    bool backend = false;

    Rendering() {
        require(SDL_Init(SDL_INIT_VIDEO), SDL_GetError());
    }

    void start() {
        window.reset(SDL_CreateWindow("Progress component fixture", 640, 430, 0));
        require(bool(window), SDL_GetError());
        renderer.reset(SDL_CreateRenderer(window.get(), "software"));
        require(bool(renderer), SDL_GetError());
        ImGui::CreateContext();
        ImGui::GetIO().IniFilename = nullptr;
        input = ImGui_ImplSDL3_InitForSDLRenderer(window.get(), renderer.get());
        require(input, "No fixture input backend");
        backend = ImGui_ImplSDLRenderer3_Init(renderer.get());
        require(backend, "No fixture render backend");
    }

    ~Rendering() {
        if (backend) ImGui_ImplSDLRenderer3_Shutdown();
        if (input) ImGui_ImplSDL3_Shutdown();
        if (ImGui::GetCurrentContext()) ImGui::DestroyContext();
        renderer.reset();
        window.reset();
        SDL_Quit();
    }
};

void verify(const AccessibilityTree& tree) {
    require(tree.Validate() && tree.nodes.size() == 6 && !tree.overflow, "Invalid progress semantics");
    const auto& nodes = tree.nodes;
    require(nodes[0].name == "Downloading model" && nodes[0].numericValue > .39 && nodes[0].numericValue < .41,
        "Known transfer size did not publish its host-provided fraction");
    require(nodes[1].name == "Scanning files" && nodes[1].state.busy,
        "Unknown index length did not publish indeterminate progress");
    require(!nodes[2].state.busy && nodes[2].numericValue == .25,
        "Paused progress did not retain the last reported amount");
    require(!nodes[3].state.busy && nodes[3].numericValue == 1,
        "Completed progress did not bound the finished amount");
    require(nodes[4].state.invalid && !nodes[4].state.busy,
        "Failed progress appeared active or valid");
    require(nodes[5].state.busy, "The compact rail dropped the indeterminate state");
    for (const auto& node : nodes)
        require(node.role == SemanticRole::Progress && node.state.readOnly &&
            node.maximum.x <= 640 && node.maximum.y <= 430 && node.minimum.y < node.maximum.y,
            "Progress state or viewport placement was invalid");
}

void render(const char* output) {
    Rendering host;
    host.start();
    // A second host uses the same component with its own accent, text size,
    // time and progress data, and links no search or model SDK.
    auto palette = planb::app::desktop::reading_room;
    palette.brand.accent = rgb(0x314d83);
    auto theme = make_theme(palette);
    theme.motion.reducedMotion = true;
    apply_theme(palette, theme, 1.5f);
    require(ImGui::GetStyle().FontScaleMain == 1.5f && theme.semantic.accent.z > theme.semantic.accent.x,
        "Alternate theme or font size did not apply");

    std::array<SemanticNode, 8> storage;
    AccessibilityFrame semantics(storage);
    const imkit::ComponentOptions options{.theme = &theme, .accessibility = &semantics};
    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    semantics.Begin(1);
    ImGui::SetNextWindowPos({24, 20});
    ImGui::SetNextWindowSize({592, 390});
    ImGui::Begin("Progress examples", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
    draw_progress("transfer", {.state = ProgressState::running, .label = "Downloading model",
        .detail = "Synthetic local fixture", .value = "2 MB / 5 MB", .count = ProgressCount{2, 5}},
        ProgressPresentation::labeled, options);
    draw_progress("scan", {.state = ProgressState::running, .label = "Scanning files",
        .value = "Total unknown", .count = ProgressCount{23, 0}}, ProgressPresentation::labeled, options);
    draw_progress("pause", {.state = ProgressState::paused, .label = "Refreshing scope",
        .count = ProgressCount{2, 8}}, ProgressPresentation::labeled, options);
    draw_progress("complete", {.state = ProgressState::complete, .label = "Index ready",
        .count = ProgressCount{101, 100}}, ProgressPresentation::labeled, options);
    draw_progress("failure", {.state = ProgressState::failed, .label = "Verification failed",
        .count = std::nullopt}, ProgressPresentation::labeled, options);
    draw_progress("compact index", {.state = ProgressState::running, .count = std::nullopt},
        ProgressPresentation::rail, options);
    ImGui::End();
    verify(semantics.Tree());
    ImGui::Render();
    SDL_SetRenderDrawColor(host.renderer.get(), 252, 252, 248, 255);
    SDL_RenderClear(host.renderer.get());
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), host.renderer.get());
    std::filesystem::create_directories(std::filesystem::path(output).parent_path());
    const std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> surface(
        SDL_RenderReadPixels(host.renderer.get(), nullptr), SDL_DestroySurface);
    require(surface && SDL_SaveBMP(surface.get(), output), "Progress fixture capture failed");
    SDL_RenderPresent(host.renderer.get());
}

} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 2, "Expected output BMP path");
        render(argv[1]);
        std::cout << "Independent progress host rendered determinate, indeterminate, paused, complete and failed states\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
