// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "application.hpp"
#include "details.hpp"
#include "providers.hpp"
#include "reading_room.hpp"
#include "../gui/progress.hpp"
#include "../wire.hpp"

#include <SDL3/SDL.h>
#include <backends/imgui_impl_sdl3.h>
#include <backends/imgui_impl_sdlrenderer3.h>
#include <imgui.h>
#include <imkit/widgets.h>
#include <planb/search.h>

#define CLAY_IMPLEMENTATION
#include <clay.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace planb::app::desktop {
namespace {

ImU32 color(ImVec4 value) { return ImGui::ColorConvertFloat4ToU32(value); }

void fill(ImDrawList& draw, ImVec2 min, ImVec2 max, ImVec4 value, float rounding = 0) {
    draw.AddRectFilled(min, max, color(value), rounding);
}

// Render only complete UTF-8 scalars. Keep the end of paths and names in view.
std::string elide(std::string_view value, float width) {
    auto measure = [](std::string_view text) {
        return ImGui::CalcTextSize(text.data(), text.data() + text.size()).x;
    };
    if (value.empty() || width <= 0)
        return {};
    if (measure(value) <= width)
        return std::string(value);
    constexpr std::string_view ellipsis = "…";
    if (measure(ellipsis) > width)
        return {};
    std::vector<size_t> positions{0};
    for (size_t byte = 0; byte < value.size();) {
        byte += std::max<size_t>(1, scalar_size(value, byte));
        positions.push_back(byte);
    }
    size_t low = 0;
    size_t high = positions.size() - 1;
    const auto compose = [&](size_t keep) {
        return std::string(value.substr(0, positions[(keep + 1) / 2])) + std::string(ellipsis) +
            std::string(value.substr(positions[positions.size() - 1 - keep / 2]));
    };
    while (low < high) {
        const auto middle = low + (high - low + 1) / 2;
        if (measure(compose(middle)) <= width)
            low = middle;
        else
            high = middle - 1;
    }
    return compose(low);
}

std::string one_line(std::string value) {
    for (auto& byte : value)
        if (static_cast<unsigned char>(byte) < 32 || byte == 127)
            byte = ' ';
    return value;
}

void draw_text(ImDrawList& draw, ImVec2 at, ImVec4 value, const std::string& text) {
    draw.AddText(at, color(value), text.data(), text.data() + text.size());
}

void text(std::string_view value, ImVec4 tone = ImGui::GetStyleColorVec4(ImGuiCol_Text)) {
    ImGui::PushStyleColor(ImGuiCol_Text, tone);
    if (!value.empty())
        ImGui::TextUnformatted(value.data(), value.data() + value.size());
    ImGui::PopStyleColor();
}

void focus_outline(ImVec4 value = ImGui::GetStyleColorVec4(ImGuiCol_NavCursor)) {
    if (ImGui::IsItemFocused() || ImGui::IsItemActive())
        ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
            color(value), ImGui::GetStyle().FrameRounding, 2.f);
}

void search_icon(ImDrawList& draw, ImVec2 origin, float size, ImVec4 value) {
    const auto stroke = std::max(1.5f, size * .085f);
    draw.AddCircle({origin.x + size * .43f, origin.y + size * .43f}, size * .31f,
        color(value), 24, stroke);
    draw.AddLine({origin.x + size * .65f, origin.y + size * .65f},
        {origin.x + size * .93f, origin.y + size * .93f}, color(value), stroke);
}

void item_icon(ImDrawList& draw, ImVec2 origin, float size, bool folder, ImVec4 tone) {
    const auto col = color(tone);
    const auto stroke = std::max(1.25f, size * .07f);
    const auto p = [&](float x, float y) { return ImVec2{origin.x + size * x, origin.y + size * y}; };
    if (folder) {
        const ImVec2 outline[]{p(.07f, .29f), p(.36f, .29f), p(.46f, .40f), p(.94f, .40f),
            p(.94f, .87f), p(.07f, .87f)};
        draw.AddPolyline(outline, 6, col, ImDrawFlags_Closed, stroke);
    } else {
        const ImVec2 outline[]{p(.21f, .12f), p(.62f, .12f), p(.80f, .31f), p(.80f, .90f), p(.21f, .90f)};
        draw.AddPolyline(outline, 5, col, ImDrawFlags_Closed, stroke);
        draw.AddLine(p(.36f, .50f), p(.64f, .50f), col, stroke);
        draw.AddLine(p(.36f, .67f), p(.64f, .67f), col, stroke);
    }
}

struct IndexLabel {
    std::string text;
    ImVec4 tone;
};

IndexLabel index_label(const SearchView& view, const imkit::SemanticColors& colors) {
    switch (view.index) {
        case IndexState::no_folder: return {"No folder selected", colors.textSecondary};
        case IndexState::scanning: return {"Scanning folder…", colors.accent};
        case IndexState::ready: return {"Folder indexed", colors.success};
        case IndexState::partial: return {"Partial index · " + std::to_string(view.skipped) + " skipped", colors.warning};
        case IndexState::paused: return {"Indexing paused", colors.warning};
        case IndexState::denied: return {"Access denied", colors.error};
        case IndexState::unavailable: return {"Folder unavailable", colors.error};
    }
    return {"Folder unavailable", colors.error};
}

class VideoSession {
public:
    VideoSession() {
        if (!SDL_Init(SDL_INIT_VIDEO))
            throw std::runtime_error(SDL_GetError());
    }
    ~VideoSession() { SDL_Quit(); }
};

class GuiSession {
public:
    GuiSession(SDL_Window* window, SDL_Renderer* renderer) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        if (!ImGui_ImplSDL3_InitForSDLRenderer(window, renderer)) {
            ImGui::DestroyContext();
            throw std::runtime_error("SDL input could not initialize");
        }
        if (!ImGui_ImplSDLRenderer3_Init(renderer)) {
            ImGui_ImplSDL3_Shutdown();
            ImGui::DestroyContext();
            throw std::runtime_error("SDL rendering could not initialize");
        }
    }
    ~GuiSession() {
        ImGui_ImplSDLRenderer3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
    }
};

class ShellLayout {
public:
    ShellLayout() : storage_(Clay_MinMemorySize()) {
        const auto previous = Clay_GetCurrentContext();
        context_ = Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(storage_.size(), storage_.data()),
            {}, Clay_ErrorHandler{});
        Clay_SetCurrentContext(previous);
    }

    struct Regions {
        Clay_BoundingBox header;
        Clay_BoundingBox toolbar;
        Clay_BoundingBox results;
        Clay_BoundingBox footer;
    };

    Regions measure(ImVec2 viewport, float font_scale, float toolbar_height, bool detail) {
        const auto previous = Clay_GetCurrentContext();
        Clay_SetCurrentContext(context_);
        Clay_SetLayoutDimensions({viewport.x, viewport.y});
        const auto grow = CLAY_SIZING_GROW();
        Clay_BeginLayout();
        CLAY({.id = CLAY_ID("Desktop"), .layout = {.sizing = {grow, grow},
                .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
            CLAY({.id = CLAY_ID("Header"), .layout = {
                .sizing = {grow, CLAY_SIZING_FIXED(48 + 16 * font_scale)}}}) {}
            if (toolbar_height > 0) {
                CLAY({.id = CLAY_ID("Toolbar"), .layout = {
                    .sizing = {grow, CLAY_SIZING_FIXED(toolbar_height)}}}) {}
            }
            CLAY({.id = CLAY_ID("Results"), .layout = {.sizing = {grow, grow}}}) {}
            CLAY({.id = CLAY_ID("Footer"), .layout = {
                .sizing = {grow, CLAY_SIZING_FIXED(detail ? 39 + 20 * font_scale : 21 + 15 * font_scale)}}}) {}
        }
        Clay_EndLayout();
        Regions regions{Clay_GetElementData(CLAY_ID("Header")).boundingBox,
            Clay_GetElementData(CLAY_ID("Toolbar")).boundingBox,
            Clay_GetElementData(CLAY_ID("Results")).boundingBox,
            Clay_GetElementData(CLAY_ID("Footer")).boundingBox};
        Clay_SetCurrentContext(previous);
        return regions;
    }

private:
    std::vector<std::byte> storage_;
    Clay_Context* context_;
};

using Window = std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)>;
using Renderer = std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)>;

Window make_window(WindowOptions options) {
    Window window(SDL_CreateWindow("PlanB Search", options.width, options.height,
        SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY), SDL_DestroyWindow);
    if (!window)
        throw std::runtime_error(SDL_GetError());
    SDL_SetWindowMinimumSize(window.get(), 600, 620);
    return window;
}

Renderer make_renderer(SDL_Window* window) {
    Renderer renderer(SDL_CreateRenderer(window, nullptr), SDL_DestroyRenderer);
    if (!renderer)
        throw std::runtime_error(SDL_GetError());
    return renderer;
}

} // namespace

struct Application::Impl {
    enum class Page { search, preview, settings, filters };

    VideoSession video;
    Window window;
    Renderer renderer;
    GuiSession gui;
    ShellLayout layout;
    std::unique_ptr<FolderPicker> picker;
    FileLauncher launcher;
    std::function<void(SearchView&)> presentation;
    WorkspaceSearch workspace;
    fs::path private_base;
    LocalSettings settings;
    LocalSettings draft;
    FilterEditor filter_editor;
    Page page = Page::search;
    std::optional<Match> preview;
    fs::path preview_folder;
    std::string action_message;
    std::string settings_error;
    const gui::ThemeSpec& appearance = reading_room;
    imkit::Theme theme;
    imkit::AnimationState animation;
    float user_scale;
    float zoom = 1;
    float applied_zoom = 0;
    Filter filter;
    std::array<char, PLANB_SEARCH_CONTENT_TEXT_MAX + 1> query{};
    std::array<char, 32> extension{};
    std::string picker_error;
    std::u16string selection_key;
    std::shared_ptr<const std::vector<Match>> selected_snapshot;
    int selected = -1;
    bool focus_search = true;
    bool search_active = false;
    bool list_active = false;
    bool result_arrows = false;
    int arrow_step = 0;
    bool scroll_selection = false;
    size_t drawn_rows = 0;

    Impl(WindowOptions options, std::unique_ptr<FolderPicker> folder_picker, FileLauncher open_file,
        std::function<void(SearchView&)> present)
        : window(make_window(options)), renderer(make_renderer(window.get())), gui(window.get(), renderer.get()),
          picker(std::move(folder_picker)), launcher(std::move(open_file)), presentation(std::move(present)),
          private_base(std::move(options.private_base)), user_scale(options.font_scale) {
        const auto font_dir = native_path(SDL_GetBasePath() ? SDL_GetBasePath() : "") / "fonts";
        auto& io = ImGui::GetIO();
        const auto load = [&](const char* name) {
            const auto path = font_dir / name;
            if (!fs::is_regular_file(path))
                return io.Fonts->AddFontDefaultVector();
            const auto font_path = utf8(path);
            auto* font = io.Fonts->AddFontFromFileTTF(font_path.c_str());
            const auto fallback = font_dir / "NotoSansJP-Regular.otf";
            if (font && fs::is_regular_file(fallback)) {
                ImFontConfig merged;
                merged.MergeMode = true;
                const auto fallback_path = utf8(fallback);
                io.Fonts->AddFontFromFileTTF(fallback_path.c_str(), 0, &merged);
            }
            return font;
        };
        const auto regular = load("Inter-Regular.ttf");
        const auto emphasis = load("Inter-SemiBold.ttf");
        theme = gui::make_theme(appearance, {regular, emphasis, emphasis});
        io.FontDefault = theme.fonts.regular;
        try {
            settings = read_settings(private_base);
        } catch (const std::exception& error) {
            settings_error = error.what();
        }
        workspace.configure(settings, private_base);
    }

    void set_scale() {
        const auto dpi = std::max(1.f, SDL_GetWindowDisplayScale(window.get()));
        const auto pixels = std::max(1.f, SDL_GetWindowPixelDensity(window.get()));
        zoom = std::clamp(user_scale * std::max(1.f, dpi / pixels), 1.f, 2.5f);
        if (zoom == applied_zoom)
            return;
        applied_zoom = zoom;
        gui::apply_theme(appearance, theme, zoom);
    }

    void choose_folder() {
        if (!picker->pending()) {
            close_detail();
            picker_error.clear();
            picker->open(window.get());
        }
    }

    void close_detail() {
        if (page == Page::filters && filter_editor.busy)
            workspace.cancel_proposal();
        page = Page::search;
        preview.reset();
        action_message.clear();
        focus_search = true;
    }

    void open_settings() {
        if (page == Page::filters && filter_editor.busy)
            workspace.cancel_proposal();
        draft = settings;
        page = Page::settings;
    }

    void apply_settings() {
        try {
            write_settings(private_base, draft);
            settings = draft;
            workspace.configure(settings, private_base);
            settings_error.clear();
        } catch (const std::exception& error) {
            settings_error = error.what();
        }
    }

    void open_filters() {
        filter_editor = {};
        filter_editor.request = filter.text;
        constexpr std::array fields{"extension", "kind", "under", "modified_from", "modified_through"};
        for (const auto& condition : filter.conditions) {
            const auto field = std::ranges::find(fields, condition.field);
            if (field != fields.end())
                filter_editor.values[static_cast<size_t>(field - fields.begin())] = condition.value;
        }
        page = Page::filters;
    }

    void apply_filters() {
        auto candidate = filter;
        candidate.conditions = filter_editor.conditions();
        const auto reviewed = inspect_filters(candidate);
        filter_editor.message = reviewed.status;
        if (!reviewed.ready)
            return;
        filter.conditions = reviewed.conditions;
        if (!filter_editor.summary.empty() && filter.text == filter_editor.request) {
            query.fill(0);
            filter.text.clear();
        }
        workspace.search(filter);
        close_detail();
    }

    void propose_filters() {
        if (filter_editor.busy || filter_editor.request.empty())
            return;
        filter_editor.busy = true;
        filter_editor.saw_request = true;
        workspace.propose_filters(filter_editor.request);
    }

    void show_preview(const SearchView& view) {
        if (!view.searching && selected >= 0 && static_cast<size_t>(selected) < view.matches->size()) {
            preview = view.matches->at(static_cast<size_t>(selected));
            preview_folder = view.folder;
            page = Page::preview;
            action_message.clear();
        }
    }

    void activate_detail() {
        if (page == Page::settings) {
            apply_settings();
        } else if (page == Page::filters) {
            apply_filters();
        } else if (page == Page::preview && preview) {
            const auto folder = workspace.view().folder;
            if (folder != preview_folder || !open_selected(folder, preview->locator, launcher))
                action_message = "File opening blocked. Choose a readable document or media file in this folder.";
            else
                action_message.clear();
        }
    }

    void accept_folder() {
        if (auto result = picker->take()) {
            picker_error = std::move(result->error);
            if (!result->folder.empty()) {
                selected = -1;
                selection_key.clear();
                workspace.choose(std::move(result->folder));
                focus_search = true;
            }
        }
    }

    void header(const Clay_BoundingBox& region, float margin) {
        auto& draw = *ImGui::GetWindowDrawList();
        fill(draw, {0, region.y}, {region.width, region.y + region.height}, appearance.chrome);
        const auto mark = 32.f + (zoom - 1) * 5;
        const auto mark_top = (region.height - mark) / 2;
        fill(draw, {margin, mark_top}, {margin + mark, mark_top + mark}, appearance.chrome_mark, 7);
        search_icon(draw, {margin + mark * .22f, mark_top + mark * .22f}, mark * .56f, appearance.chrome);
        ImGui::PushFont(theme.fonts.emphasis, theme.typography.title);
        draw_text(draw, {margin + mark + 12, (region.height - ImGui::GetFontSize()) / 2}, appearance.chrome_text,
            "PlanB Search");
        ImGui::PopFont();

        ImGui::PushFont(theme.fonts.regular, theme.typography.caption);
        const char* scale = user_scale == 2 ? "Text 200%" : "Text 100%";
        const auto width = ImGui::CalcTextSize(scale).x + 24;
        const char* navigation = page == Page::search ? "Settings" : "Search";
        const auto nav_width = ImGui::CalcTextSize(navigation).x + 24;
        const auto height = ImGui::GetFrameHeight();
        const auto y = (region.height - height) / 2;
        const auto show_scale = region.width >= 620 || zoom < 2;
        ImGui::SetCursorScreenPos({region.width - margin - nav_width - (show_scale ? width + 8 : 0), y});
        ImGui::PushStyleColor(ImGuiCol_Text, appearance.chrome_text);
        ImGui::PushStyleColor(ImGuiCol_Button, appearance.chrome);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, appearance.chrome_border);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, appearance.chrome_border);
        ImGui::PushStyleColor(ImGuiCol_Border, appearance.chrome_border);
        if (ImGui::Button(navigation, {nav_width, height})) {
            if (page == Page::search) open_settings();
            else close_detail();
        }
        focus_outline(appearance.chrome_mark);
        if (show_scale) {
            ImGui::SetCursorScreenPos({region.width - margin - width, y});
            if (ImGui::Button(scale, {width, height}))
                user_scale = user_scale == 2.f ? 1.f : 2.f;
            focus_outline(appearance.chrome_mark);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("Change text size");
        }
        ImGui::PopStyleColor(5);
        ImGui::PopFont();
    }

    struct ToolbarMetrics {
        bool wide;
        float row;
        int rows;
        float height;
    };

    ToolbarMetrics toolbar_metrics(float pane_width, float margin) const {
        const auto row = ImGui::GetFrameHeight() + 10;
        const auto wide = pane_width - 2 * margin >= 710 + 100 * (zoom - 1);
        const auto rows = wide ? 2 : 3;
        const auto scope_height = wide ? 28.f + 10 * zoom : 29.f + 29 * zoom;
        return {wide, row, rows, 17 + row * rows + scope_height};
    }

    void search_bar(const SearchView& view, const Clay_BoundingBox& region, float margin, ToolbarMetrics metrics) {
        const auto width = region.width - 2 * margin;
        const auto top = region.y + 16;
        const auto field_height = ImGui::GetFrameHeight();
        const auto row = metrics.row;
        const auto wide = metrics.wide;
        const auto& colors = theme.semantic;
        auto& draw = *ImGui::GetWindowDrawList();
        const auto bottom = region.y + region.height;
        fill(draw, {0, region.y}, {region.width, bottom}, colors.surface);

        ImGui::SetCursorScreenPos({margin, top});
        ImGui::SetNextItemWidth(width);
        if (focus_search) {
            ImGui::SetKeyboardFocusHere();
            focus_search = false;
        }
        const auto search_gutter = 44 + 5 * (zoom - 1);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {search_gutter, ImGui::GetStyle().FramePadding.y});
        ImGui::PushStyleColor(ImGuiCol_NavCursor, {0, 0, 0, 0});
        if (ImGui::InputTextWithHint("##Search files", "Search files", query.data(), query.size())) {
            filter.text = query.data();
            workspace.search(filter);
        }
        search_active = ImGui::IsItemActive() || ImGui::IsItemFocused();
        // ImGui scrolls long input across the frame's padding. Keep the
        // stationary icon legible while the input text scrolls underneath.
        draw.AddRectFilled({margin + 1, top + 1}, {margin + search_gutter, top + field_height - 1},
            ImGui::GetColorU32(ImGuiCol_FrameBg), std::max(0.f, ImGui::GetStyle().FrameRounding - 1),
            ImDrawFlags_RoundCornersLeft);
        focus_outline(colors.control.focused);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        const auto icon_size = 17 + 3 * zoom;
        search_icon(draw, {margin + 15, top + (field_height - icon_size) / 2}, icon_size, colors.accent);

        ImGui::SetCursorScreenPos({margin, top + row});
        const imkit::ComponentOptions parts{.theme = &theme, .animation = &animation};
        ImGui::BeginDisabled(picker->pending());
        const bool browse = imkit::ActionButton("Choose folder", imkit::ActionVariant::Primary, {}, parts);
        ImGui::EndDisabled();
        if (browse)
            choose_folder();
        ImGui::SameLine();
        ImGui::BeginDisabled(view.folder.empty());
        if (imkit::ActionButton(view.index == IndexState::paused ? "Resume###pause" : "Pause###pause",
                imkit::ActionVariant::Secondary, {}, parts)) {
            if (view.index == IndexState::paused)
                workspace.refresh();
            else
                workspace.pause();
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(view.index == IndexState::scanning || view.index == IndexState::paused);
        if (imkit::ActionButton("Refresh", imkit::ActionVariant::Secondary, {}, parts))
            workspace.refresh();
        ImGui::EndDisabled();
        ImGui::EndDisabled();

        constexpr std::array kinds{"All items", "Files only", "Folders only"};
        auto current = static_cast<size_t>(filter.kind);
        const auto kind_width = std::max(132.f, ImGui::CalcTextSize(kinds.back()).x + field_height + 21);
        const auto ext_width = std::min(width - kind_width - 10,
            std::max(176.f, ImGui::CalcTextSize("Extension (e.g. pdf)").x + 24));
        ImGui::SetCursorScreenPos({wide ? region.width - margin - ext_width - kind_width - 9 : margin,
            top + row * (wide ? 1 : 2)});
        ImGui::SetNextItemWidth(kind_width);
        if (imkit::BeginCombo("##Item kind", kinds[current])) {
            for (size_t i = 0; i < kinds.size(); ++i) {
                if (ImGui::Selectable(kinds[i], current == i)) {
                    filter.kind = static_cast<ItemKind>(i);
                    workspace.search(filter);
                }
                if (current == i)
                    ImGui::SetItemDefaultFocus();
            }
            imkit::EndCombo();
        }
        focus_outline();
        ImGui::SameLine();
        ImGui::BeginDisabled(filter.kind == ItemKind::folders);
        ImGui::SetNextItemWidth(ext_width);
        if (ImGui::InputTextWithHint("##Extension filter", "Extension (e.g. pdf)",
                extension.data(), extension.size(), ImGuiInputTextFlags_CharsNoBlank)) {
            filter.extension = extension.data() + (extension[0] == '.' ? 1 : 0);
            workspace.search(filter);
        }
        focus_outline();
        ImGui::EndDisabled();

        const auto scope_top = top + metrics.rows * row + 2;
        auto label = picker_error.empty() ? index_label(view, colors) : IndexLabel{picker_error, colors.error};
        if (view.local.busy && view.has_snapshot)
            label = {"Checking local indexes…", colors.accent};
        else if (view.local.content.availability == "Partial index" && view.index == IndexState::ready)
            label = {"Partial content index", colors.warning};
        ImGui::PushFont(theme.fonts.regular, theme.typography.caption);
        const auto label_width = std::min(width - 18, ImGui::CalcTextSize(label.text.c_str()).x);
        const auto status_x = wide ? region.width - margin - label_width - 12 : margin + 12;
        const auto status_y = scope_top + (wide || view.folder.empty() ? 0 : ImGui::GetFontSize() + 6);
        draw.AddCircleFilled({status_x - 8, status_y + ImGui::GetFontSize() * .52f}, 3.2f, color(label.tone));
        draw_text(draw, {status_x, status_y}, label.tone, elide(label.text, label_width + 1));
        if (!view.folder.empty()) {
            const auto full_path = one_line(utf8(view.folder));
            const auto name = one_line(utf8(view.folder.filename()));
            const auto room = wide ? std::max(0.f, status_x - margin - 24) : width;
            const auto shown = elide(name.empty() ? full_path : name, room);
            draw_text(draw, {margin, scope_top}, colors.textSecondary, shown);
            if (shown != full_path && ImGui::IsMouseHoveringRect({margin, scope_top},
                    {margin + room, scope_top + ImGui::GetFontSize()})) {
                ImGui::BeginTooltip();
                ImGui::PushTextWrapPos(400);
                text(full_path);
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            }
        }
        ImGui::PopFont();

        draw.AddLine({0, bottom}, {region.width, bottom}, color(appearance.divider));
        if (view.index == IndexState::scanning || view.local.busy) {
            // Folder acquisition supplies no total, so render an indeterminate rail.
            ImGui::SetCursorScreenPos({margin, bottom - 10});
            if (ImGui::BeginChild("##Index progress", {width, 8}, ImGuiChildFlags_None,
                    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
                fill(*ImGui::GetWindowDrawList(), {margin, bottom - 10}, {margin + width, bottom - 2}, colors.surface);
                gui::draw_progress("scan", {.state = gui::ProgressState::running, .label = label.text.c_str(),
                    .count = std::nullopt}, gui::ProgressPresentation::rail, parts);
            }
            ImGui::EndChild();
        }
    }

    void select(const SearchView& view) {
        const auto& rows = *view.matches;
        if (selected_snapshot != view.matches) {
            selected_snapshot = view.matches;
            const auto previous = std::ranges::find(rows, selection_key, &Match::locator);
            selected = previous == rows.end() ? -1 : static_cast<int>(previous - rows.begin());
            scroll_selection = selected >= 0;
        }
        const auto step = std::exchange(arrow_step, 0);
        if (!rows.empty() && step != 0) {
            selected = std::clamp(selected + step, 0, static_cast<int>(rows.size()) - 1);
            selection_key = rows[static_cast<size_t>(selected)].locator;
            scroll_selection = true;
        }
    }

    void result_row(const Match& match, int index, float row_height, float width) {
        const auto& colors = theme.semantic;
        const bool active = index == selected;
        const auto at = ImGui::GetCursorScreenPos();
        const auto right = at.x + width;
        auto& draw = *ImGui::GetWindowDrawList();
        ImGui::PushID(index);
        if (ImGui::Selectable("##Match", active, 0, {width, row_height})) {
            selected = index;
            selection_key = match.locator;
        }
        list_active |= ImGui::IsItemFocused() || ImGui::IsItemActive();
        const auto tooltip = ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal);
        ImGui::PopID();

        if (active) {
            fill(draw, at, {right, at.y + row_height - 1}, colors.control.selected, 5);
            draw.AddRect(at, {right, at.y + row_height - 1}, color(appearance.selected_border), 5);
        } else {
            draw.AddLine({at.x, at.y + row_height - 1}, {right, at.y + row_height - 1}, color(appearance.divider));
        }
        if (ImGui::IsItemFocused())
            draw.AddRect({at.x + 2, at.y + 2}, {right - 2, at.y + row_height - 3},
                color(colors.control.focused), 4, 2.f);

        const auto folder = match.kind == PLANB_SEARCH_KIND_DIRECTORY;
        const auto mark = 32 + 8 * (zoom - 1);
        const auto mark_top = at.y + (row_height - mark) / 2;
        fill(draw, {at.x + 10, mark_top}, {at.x + 10 + mark, mark_top + mark},
            active ? appearance.selected_mark : colors.surface, 6);
        item_icon(draw, {at.x + 10 + mark * .22f, mark_top + mark * .22f}, mark * .56f, folder, colors.accent);

        const auto x = at.x + 22 + mark;
        const auto y = at.y + (row_height - (theme.typography.body + theme.typography.caption) * zoom - 4) / 2;
        const auto kind = folder ? std::string("Folder") : one_line(utf8(native_path(match.name).extension()));
        const auto wide = width >= 725;
        const auto kind_width = wide ? 104.f + 18 * zoom : 0;
        const auto text_width = std::max(1.f, right - x - 12 - kind_width);
        ImGui::PushFont(theme.fonts.emphasis, theme.typography.body);
        draw_text(draw, {x, y}, colors.text, elide(one_line(match.name), text_width));
        ImGui::PopFont();
        ImGui::PushFont(theme.fonts.regular, theme.typography.caption);
        const auto path = native_path(match.path);
        const auto parent = path.parent_path();
        const auto shown = elide(parent.empty() ? "Root folder" : one_line(utf8(parent)), text_width);
        draw_text(draw, {x, y + theme.typography.body * zoom + 4}, colors.textSecondary, shown);
        if (wide)
            draw_text(draw, {right - kind_width + 12, at.y + (row_height - theme.typography.caption * zoom) / 2},
                colors.textSecondary,
                elide(kind.empty() ? "File" : kind, kind_width - 24));
        if (tooltip) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(430);
            text(one_line(match.path));
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
        ImGui::PopFont();
        ++drawn_rows;
    }

    void results(const SearchView& view, const Clay_BoundingBox& region, float margin) {
        const auto& colors = theme.semantic;
        auto& draw = *ImGui::GetWindowDrawList();
        const auto top = region.y;
        const auto end = region.y + region.height;
        fill(draw, {0, top + 1}, {region.width, end}, colors.canvas);
        const auto& rows = *view.matches;
        const auto heading_top = top + 15;
        select(view);
        ImGui::SetCursorScreenPos({margin, heading_top});
        ImGui::PushFont(theme.fonts.emphasis, theme.typography.heading);
        text(filter.text.empty() && filter.conditions.empty() ? "Browse files" : "Search results");
        ImGui::PopFont();
        const auto heading_right = ImGui::GetItemRectMax().x;
        const auto action_width = ImGui::CalcTextSize("Preview").x + 24;
        const auto filter_label = filter.conditions.empty() ? std::string("Filters") :
            "Filters (" + std::to_string(filter.conditions.size()) + ")";
        const auto filter_width = ImGui::CalcTextSize(filter_label.c_str()).x + 24;
        const auto action_x = region.width - margin - action_width;
        const auto filter_x = action_x - filter_width - 8;
        if (view.has_snapshot && filter_x - heading_right >= 100) {
            const auto amount = view.searching ? std::string("Searching…") :
                std::to_string(rows.size()) + (view.limited ? "+" : "") + (rows.size() == 1 ? " item" : " items");
            ImGui::PushFont(theme.fonts.regular, theme.typography.caption);
            const auto status_width = ImGui::CalcTextSize(amount.c_str()).x;
            if (filter_x - heading_right >= status_width + 20)
                draw_text(draw, {filter_x - 12 - status_width, heading_top + 5}, colors.textSecondary, amount);
            ImGui::PopFont();
        }
        const auto compact_actions = filter_x - heading_right < 10;
        const auto action_y = compact_actions ? heading_top + theme.typography.heading * zoom + 5 : heading_top - 5;
        ImGui::SetCursorScreenPos({filter_x, action_y});
        if (imkit::ActionButton((filter_label + "###typed-filters").c_str(), imkit::ActionVariant::Secondary,
                {filter_width, 0}, {.theme = &theme}))
            open_filters();
        ImGui::SameLine(0, 8);
        ImGui::BeginDisabled(view.searching || selected < 0);
        if (imkit::ActionButton("Preview", imkit::ActionVariant::Secondary, {action_width, 0}, {.theme = &theme}))
            show_preview(view);
        ImGui::EndDisabled();
        auto content_top = std::max(heading_top + theme.typography.heading * zoom + 12,
            action_y + ImGui::GetFrameHeight() + 8);
        if (!view.error.empty()) {
            ImGui::SetCursorScreenPos({margin, content_top});
            const auto error = elide(view.error, region.width - 2 * margin);
            text(error, colors.error);
            content_top += ImGui::GetTextLineHeight() + 8;
        }
        draw.AddLine({margin, content_top}, {region.width - margin, content_top}, color(appearance.divider));
        drawn_rows = 0;
        list_active = false;
        const auto height = std::max(1.f, end - content_top - 3);
        ImGui::SetCursorScreenPos({margin, content_top + 1});
        ImGui::BeginChild("##Results", {region.width - 2 * margin, height}, ImGuiChildFlags_None,
            rows.empty() ? ImGuiWindowFlags_NoScrollbar : ImGuiWindowFlags_None);
        if (rows.empty()) {
            empty_results(view, height);
        } else {
            const auto row_height = std::round((theme.typography.body + theme.typography.caption + 3) * zoom + 25);
            if (scroll_selection && selected >= 0) {
                const auto row_top = selected * row_height;
                const auto scroll = ImGui::GetScrollY();
                if (row_top < scroll)
                    ImGui::SetScrollY(row_top);
                else if (row_top + row_height > scroll + height)
                    ImGui::SetScrollY(row_top + row_height - height);
                scroll_selection = false;
            }
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(rows.size()), row_height);
            const auto row_width = ImGui::GetContentRegionAvail().x;
            while (clipper.Step())
                for (auto index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index)
                    result_row(rows[static_cast<size_t>(index)], index, row_height, row_width);
            ImGui::PopStyleVar();
        }
        ImGui::EndChild();
        result_arrows = (search_active || list_active) &&
            !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    }

    void empty_results(const SearchView& view, float height) {
        const char* title = "No matching files";
        const char* help = "Try a different search or clear the filters.";
        if (view.index == IndexState::no_folder) {
            title = "Choose a folder to search";
            help = "PlanB Search indexes the folder you choose.";
        } else if (view.index == IndexState::scanning || view.searching) {
            title = view.searching ? "Finding matches…" : "Scanning your folder…";
            help = "You can enter a search while the index gets ready.";
        } else if (view.index == IndexState::paused && !view.has_snapshot) {
            title = "Indexing is paused";
            help = "Resume to finish checking this folder.";
        } else if (view.index == IndexState::denied || view.index == IndexState::unavailable) {
            title = view.index == IndexState::denied ? "This folder can't be read" : "This folder is unavailable";
            help = "Check its permissions or choose another folder.";
        }
        ImGui::SetCursorPos({12, std::clamp(height * .18f, 16.f, 56.f)});
        ImGui::PushFont(theme.fonts.emphasis, (theme.typography.body + theme.typography.heading) / 2);
        text(title);
        ImGui::PopFont();
        ImGui::SetCursorPosX(12);
        ImGui::PushStyleColor(ImGuiCol_Text, theme.semantic.textSecondary);
        ImGui::TextWrapped("%s", help);
        ImGui::PopStyleColor();
    }

    void footer(const Clay_BoundingBox& region, float margin) {
        auto& draw = *ImGui::GetWindowDrawList();
        fill(draw, {0, region.y}, {region.width, region.y + region.height}, theme.semantic.surface);
        draw.AddLine({0, region.y}, {region.width, region.y}, color(appearance.divider));
        ImGui::PushFont(theme.fonts.regular, theme.typography.caption);
        const auto y = region.y + (region.height - ImGui::GetFontSize()) / 2;
        draw_text(draw, {margin, y}, theme.semantic.textSecondary, "Ctrl+F  Search");
        const auto left = margin + ImGui::CalcTextSize("Ctrl+F  Search").x + 26;
        const auto width = ImGui::CalcTextSize("Ctrl+O  Choose folder").x;
        if (left + width <= region.width - margin)
            draw_text(draw, {left, y}, theme.semantic.textSecondary, "Ctrl+O  Choose folder");
        const auto next = left + width + 26;
        if (next + ImGui::CalcTextSize("Up / Down  Select · Enter  Preview").x <= region.width - margin)
            draw_text(draw, {next, y}, theme.semantic.textSecondary, "Up / Down  Select · Enter  Preview");
        ImGui::PopFont();
    }

    void detail_body(const SearchView& view, const Clay_BoundingBox& region, float margin) {
        ImGui::SetCursorScreenPos({0, region.y});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {margin, 18});
        ImGui::PushID(static_cast<int>(page));
        if (ImGui::BeginChild("##Detail", {region.width, region.height}, ImGuiChildFlags_AlwaysUseWindowPadding)) {
            if (page == Page::settings) {
                draw_settings(draft, view.local, settings_error, user_scale, theme);
            } else if (page == Page::filters) {
                filter_editor.show(view.preview);
                if (draw_filters(filter_editor, theme))
                    propose_filters();
            } else if (preview) {
                draw_preview(*preview, view, action_message, theme);
            }
        }
        ImGui::EndChild();
        ImGui::PopID();
        ImGui::PopStyleVar();
    }

    void detail_footer(const SearchView& view, const Clay_BoundingBox& region, float margin) {
        auto& draw = *ImGui::GetWindowDrawList();
        fill(draw, {0, region.y}, {region.width, region.y + region.height}, theme.semantic.surface);
        draw.AddLine({0, region.y}, {region.width, region.y}, color(appearance.divider));
        const auto y = region.y + (region.height - ImGui::GetFrameHeight()) / 2;
        const imkit::ComponentOptions parts{.theme = &theme, .animation = &animation};
        const char* action = page == Page::settings ? "Apply settings" : page == Page::filters ? "Apply filters" : "Open file";
        const auto width = ImGui::CalcTextSize(action).x + 24;
        ImGui::SetCursorScreenPos({region.width - margin - width, y});
        ImGui::BeginDisabled(page == Page::preview && (!preview || preview->kind != PLANB_SEARCH_KIND_FILE));
        if (imkit::ActionButton(action, imkit::ActionVariant::Primary, {width, 0}, parts))
            activate_detail();
        ImGui::EndDisabled();
        if (page == Page::preview && preview && supported_media(native_path(preview->name))) {
            ImGui::SetCursorScreenPos({margin, y});
            ImGui::BeginDisabled(settings.speech == ModelChoice::off);
            if (imkit::ActionButton(view.local.transcribing ? "Cancel transcript" : "Index transcript",
                    imkit::ActionVariant::Secondary, {}, parts)) {
                if (view.local.transcribing) workspace.cancel_transcript();
                else workspace.transcribe(preview->locator);
            }
            ImGui::EndDisabled();
        }
        if (page == Page::filters && !filter.conditions.empty()) {
            ImGui::SetCursorScreenPos({margin, y});
            if (imkit::ActionButton("Clear applied filters", imkit::ActionVariant::Secondary, {}, parts)) {
                filter.conditions.clear();
                workspace.search(filter);
                close_detail();
            }
        }
    }

    void shortcut(ImGuiKey key, bool repeat) {
        if (repeat)
            return;
        if (key == ImGuiKey_F)
            close_detail();
        else if (key == ImGuiKey_O)
            choose_folder();
        else if (key == ImGuiKey_R)
            workspace.refresh();
    }

    SearchView displayed_view() const {
        auto view = workspace.view();
        if (presentation)
            presentation(view);
        return view;
    }

    bool frame(const fs::path& capture) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            const auto keyboard = event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP;
            if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
                const auto ctrl = (event.key.mod & SDL_KMOD_CTRL) != 0;
                const auto enter = event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER;
                if (ctrl && event.key.key == SDLK_COMMA) {
                    open_settings();
                    continue;
                }
                if (ctrl && (event.key.mod & SDL_KMOD_SHIFT) && event.key.key == SDLK_F) {
                    open_filters();
                    continue;
                }
                if (ctrl && event.key.key == SDLK_P && page == Page::filters) {
                    propose_filters();
                    continue;
                }
                if (ctrl && enter && page != Page::search) {
                    activate_detail();
                    continue;
                }
                if (!ctrl && enter && page == Page::search && result_arrows && selected >= 0) {
                    show_preview(displayed_view());
                    continue;
                }
                if (event.key.key == SDLK_ESCAPE && page != Page::search &&
                    !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
                    close_detail();
                    continue;
                }
            }
            if (keyboard && page == Page::search && result_arrows && (event.key.key == SDLK_UP || event.key.key == SDLK_DOWN)) {
                if (event.type == SDL_EVENT_KEY_DOWN)
                    arrow_step += event.key.key == SDLK_DOWN ? 1 : -1;
                continue;
            }
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
                return false;
            if (event.type == SDL_EVENT_KEY_DOWN && (event.key.mod & SDL_KMOD_CTRL)) {
                constexpr std::array keys{std::pair{SDLK_F, ImGuiKey_F},
                    std::pair{SDLK_O, ImGuiKey_O}, std::pair{SDLK_R, ImGuiKey_R}};
                for (const auto& [sdl, imgui] : keys)
                    if (event.key.key == sdl)
                        shortcut(imgui, event.key.repeat);
            }
        }
        accept_folder();
        set_scale();
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        const auto viewport = ImGui::GetIO().DisplaySize;
        const auto margin = viewport.x >= 870 ? 32.f : 18.f;
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(viewport);
        ImGui::Begin("PlanB workspace", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        const auto metrics = toolbar_metrics(viewport.x, margin);
        const bool details = page != Page::search;
        const auto regions = layout.measure(viewport, zoom, details ? 0.f : metrics.height, details);
        const auto view = displayed_view();
        header(regions.header, margin);
        if (details && page != Page::search) {
            detail_body(view, regions.results, margin);
            detail_footer(view, regions.footer, margin);
        } else if (!details && page == Page::search) {
            search_bar(view, regions.toolbar, margin, metrics);
            results(view, regions.results, margin);
            footer(regions.footer, margin);
        }
        ImGui::End();
        ImGui::Render();
        const auto background = theme.semantic.canvas;
        SDL_SetRenderDrawColorFloat(renderer.get(), background.x, background.y, background.z, background.w);
        SDL_RenderClear(renderer.get());
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer.get());
        if (!capture.empty()) {
            const std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> surface(
                SDL_RenderReadPixels(renderer.get(), nullptr), SDL_DestroySurface);
            if (!surface || !SDL_SaveBMP(surface.get(), utf8(capture).c_str()))
                throw std::runtime_error(SDL_GetError());
        }
        SDL_RenderPresent(renderer.get());
        return true;
    }
};

Application::Application(WindowOptions options, std::unique_ptr<FolderPicker> picker, FileLauncher launcher,
    std::function<void(SearchView&)> presentation)
    : app_(std::make_unique<Impl>(std::move(options), std::move(picker), std::move(launcher), std::move(presentation))) {}
Application::~Application() = default;

bool Application::frame(const fs::path& capture) { return app_->frame(capture); }
uint32_t Application::window_id() const { return SDL_GetWindowID(app_->window.get()); }
SearchView Application::search_view() const { return app_->workspace.view(); }
std::string Application::selected_path() const {
    return app_->selected < 0 ? "" : app_->selected_snapshot->at(static_cast<size_t>(app_->selected)).path;
}
bool Application::search_focused() const { return app_->search_active; }
size_t Application::rendered_rows() const { return app_->drawn_rows; }
std::string Application::action_status() const { return app_->action_message; }

int run() {
    try {
        const std::unique_ptr<char, decltype(&SDL_free)> pref(SDL_GetPrefPath("PlanB", "Search"), SDL_free);
        WindowOptions options;
        if (pref)
            options.private_base = native_path(pref.get()).lexically_normal();
        Application app(std::move(options));
        while (app.frame())
            SDL_Delay(16);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "PlanB Search: " << error.what() << '\n';
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "PlanB Search", error.what(), nullptr);
        return 5;
    }
}

} // namespace planb::app::desktop
