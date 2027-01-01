// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "details.hpp"
#include "../wire.hpp"
#include "../gui/progress.hpp"

#include <imkit/widgets.h>
#include <misc/cpp/imgui_stdlib.h>

#include <algorithm>
#include <array>
#include <cstdio>

namespace planb::app::desktop {
namespace {

constexpr std::array fields{"extension", "kind", "under", "modified_from", "modified_through"};
constexpr std::array field_labels{"Extension", "Item kind", "Under folder", "Modified from", "Modified through"};
constexpr std::array field_hints{"For example, pdf", "file or directory", "Folder relative to the selected scope",
    "YYYY-MM-DD", "YYYY-MM-DD"};

void wrapped(std::string_view value, ImVec4 tone) {
    if (value.empty())
        return;
    ImGui::PushStyleColor(ImGuiCol_Text, tone);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(value.data(), value.data() + value.size());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

void heading(std::string_view title, const imkit::Theme& theme) {
    imkit::PushTextRole(theme, imkit::TextRole::Heading);
    wrapped(title, theme.semantic.text);
    imkit::PopTextRole();
}

void section(std::string_view title, const imkit::Theme& theme) {
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    heading(title, theme);
}

void input(const char* label, std::string& value, const char* placeholder, const imkit::Theme& theme,
    bool focus = false) {
    wrapped(label, theme.semantic.text);
    ImGui::PushID(label);
    ImGui::SetNextItemWidth(-1);
    if (focus) ImGui::SetKeyboardFocusHere();
    ImGui::InputTextWithHint("##value", placeholder, &value);
    ImGui::PopID();
}

std::string bytes_label(const std::optional<uint64_t>& available) {
    if (!available)
        return "unmeasured";
    constexpr std::array units{"B", "KiB", "MiB", "GiB", "TiB"};
    auto amount = static_cast<double>(*available);
    size_t i = 0;
    while (amount >= 1024 && i + 1 < units.size()) {
        amount /= 1024;
        ++i;
    }
    char buffer[40];
    std::snprintf(buffer, sizeof(buffer), i ? "%.1f %s" : "%.0f %s", amount, units[i]);
    return buffer;
}

void choice(const char* id, const char* label, ModelChoice& selected, const FeatureStatus& status,
    const imkit::Theme& theme, const char* qualified, const char* alternative = nullptr) {
    ImGui::PushID(id);
    const std::array labels{"Off", "Auto", qualified, alternative};
    const auto selected_index = static_cast<size_t>(selected);
    const auto x = ImGui::GetCursorScreenPos().x;
    const auto room = ImGui::GetContentRegionAvail().x;
    auto label_room = 148.f;
    for (const auto* option : labels)
        if (option)
            label_room = std::max(label_room, ImGui::CalcTextSize(option).x + ImGui::GetFrameHeight() + 16);
    const auto choice_width = std::min(room, label_room);
    const auto label_width = ImGui::CalcTextSize(label).x;
    const bool inline_choice = room >= label_width + choice_width + 16;
    if (inline_choice) ImGui::AlignTextToFramePadding();
    wrapped(label, theme.semantic.text);
    if (inline_choice) {
        ImGui::SameLine();
        ImGui::SetCursorScreenPos({x + room - choice_width, ImGui::GetCursorScreenPos().y});
    }
    ImGui::SetNextItemWidth(choice_width);
    if (imkit::BeginCombo("##model", labels[selected_index])) {
        for (size_t i = 0; i < labels.size() && labels[i]; ++i) {
            if (ImGui::Selectable(labels[i], i == selected_index))
                selected = static_cast<ModelChoice>(i);
            if (i == selected_index)
                ImGui::SetItemDefaultFocus();
        }
        imkit::EndCombo();
    }
    const auto label_status = status.device.empty() ? status.availability : status.device + " · " + status.availability;
    if (label_status != "Off" || selected != ModelChoice::off) {
        imkit::PushTextRole(theme, imkit::TextRole::Caption);
        wrapped(label_status, theme.semantic.textSecondary);
        if (!status.detail.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(420);
            ImGui::TextUnformatted(status.detail.c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
        imkit::PopTextRole();
    }
    ImGui::PopID();
}

void artifact(const char* title, QualifiedArtifact& value, const imkit::Theme& theme) {
    if (ImGui::CollapsingHeader(title)) {
        ImGui::PushID(title);
        input("Library or executable", value.path, "Absolute local path", theme);
        input("Manifest bytes", value.bytes, "Exact size from the release manifest", theme);
        input("Manifest SHA-256", value.digest, "64 lowercase hexadecimal digits", theme);
        ImGui::PopID();
    }
}

} // namespace

void FilterEditor::show(const FilterPreview& proposal) {
    if (!saw_request || proposal.busy)
        return;
    saw_request = false;
    busy = false;
    message = proposal.status;
    summary = proposal.summary;
    if (proposal.ready) {
        values = {};
        focus_extension = true;
        for (const auto& item : proposal.conditions) {
            const auto field = std::ranges::find(fields, item.field);
            if (field != fields.end())
                values[static_cast<size_t>(field - fields.begin())] = item.value;
        }
    }
}

std::vector<Condition> FilterEditor::conditions() const {
    std::vector<Condition> rows;
    for (size_t i = 0; i < values.size(); ++i)
        if (!values[i].empty())
            rows.push_back({fields[i], values[i]});
    return rows;
}

bool draw_filters(FilterEditor& editor, const imkit::Theme& theme) {
    heading("Search filters", theme);
    wrapped("Preview a request or enter filters directly. Apply searches only the current folder.",
        theme.semantic.textSecondary);
    input("Query for BotPsy", editor.request, "Find PDF files under \"Reports\"", theme);
    ImGui::BeginDisabled(editor.busy || editor.request.empty());
    const bool propose = imkit::ActionButton(editor.busy ? "Preparing preview…###propose" : "Preview filters###propose",
        imkit::ActionVariant::Secondary, {}, {.theme = &theme});
    ImGui::EndDisabled();
    wrapped(editor.message, theme.semantic.textSecondary);
    wrapped(editor.summary, theme.semantic.textSecondary);
    section("Review and edit", theme);
    for (size_t i = 0; i < field_labels.size(); ++i)
        input(field_labels[i], editor.values[i], field_hints[i], theme, i == 0 && editor.focus_extension);
    editor.focus_extension = false;
    return propose;
}

void draw_settings(LocalSettings& draft, const LocalReport& report, std::string_view message,
    float& font_scale, const imkit::Theme& theme) {
    const auto padding = ImGui::GetStyle().FramePadding;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {padding.x, std::max(5.f, padding.y - 3)});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {9, 6});
    heading("Local settings", theme);
    wrapped("Offline · Local files and models", theme.semantic.accent);
    wrapped("Indexes " + bytes_label(report.index_bytes) + "   ·   Shared cache " + bytes_label(report.cache_bytes),
        theme.semantic.textSecondary);
    wrapped(message, theme.semantic.error);
    wrapped(report.message, theme.semantic.textSecondary);
    if (report.busy) wrapped("Checking local providers…", theme.semantic.textSecondary);

    heading("Device request", theme);
    const char* mode = draft.hardware ? "Hardware accelerated (ONNX)" : "CPU";
    ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 23));
    if (imkit::BeginCombo("##Device request", mode)) {
        if (ImGui::Selectable("CPU", !draft.hardware)) draft.hardware = false;
        if (ImGui::Selectable("Hardware accelerated (ONNX)", draft.hardware)) draft.hardware = true;
        imkit::EndCombo();
    }
    if (draft.hardware != report.requested_hardware)
        wrapped(report.requested_hardware ? "Applied request: Hardware accelerated (ONNX)" : "Applied request: CPU",
            theme.semantic.textSecondary);
    if (draft.hardware) {
        ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 15));
        if (imkit::BeginCombo("##Experimental device", draft.experimental_gpu ? "OpenVINO GPU" : "OpenVINO NPU")) {
            if (ImGui::Selectable("OpenVINO NPU", !draft.experimental_gpu)) draft.experimental_gpu = false;
            if (ImGui::Selectable("OpenVINO GPU", draft.experimental_gpu)) draft.experimental_gpu = true;
            imkit::EndCombo();
        }
        if (report.requested_hardware && draft.experimental_gpu != report.requested_experimental_gpu)
            wrapped(report.requested_experimental_gpu ? "Applied experimental device: GPU" : "Applied experimental device: NPU",
                theme.semantic.textSecondary);
    }

    section("Local model packs", theme);
    choice("embedding", "Embeddings", draft.embedding, report.embedding, theme, "E5 INT8", "E5 FP16 (experimental)");
    choice("reranking", "Reranking", draft.reranking, report.reranking, theme, "mMARCO INT8", "mMARCO float (experimental)");
    choice("filters", "BotPsy filters · CPU GGUF", draft.filters, report.filters, theme, "BotPsy GGUF");
    choice("speech", "Transcript indexing · CPU", draft.speech, report.speech, theme,
        "Whisper Turbo", "Whisper Tiny");

    if (ImGui::GetContentRegionAvail().x < 620)
        ImGui::Spacing();
    if (ImGui::CollapsingHeader("Local paths and providers")) {
        wrapped("Auto uses the qualified CPU model. Experimental models require their own local publisher files.",
            theme.semantic.textSecondary);
        input("Recoll bundle", draft.recoll_bundle, "Approved local Plan A bundle directory", theme);
        wrapped(report.content.availability + (report.content.detail.empty() ? "" : " · " + report.content.detail),
            theme.semantic.textSecondary);
        input("ONNX Runtime", draft.runtime, "Pinned local runtime library", theme);
        input("E5 INT8 directory", draft.embedding_directory, "Optional publisher snapshot directory", theme);
        input("mMARCO INT8 directory", draft.reranker_directory, "Optional publisher snapshot directory", theme);
        input("BotPsy GGUF file", draft.filter_model, "Optional verified local model file", theme);
        input("Whisper model file", draft.speech_model, "Optional verified local GGML file", theme);
        input("OpenVINO Runtime", draft.openvino_runtime, "Pinned openvino_c.dll in the local runtime folder", theme);
        input("E5 FP16 directory", draft.experimental_embedding_directory, "Required for experimental embeddings", theme);
        input("mMARCO float directory", draft.experimental_reranker_directory, "Required for experimental reranking", theme);
        artifact("Approved Transcribe CLI", draft.transcribe, theme);
        input("Transcribe release version", draft.transcribe_version, "Version from the approved release manifest", theme);
    }
    section("Appearance", theme);
    if (imkit::ActionButton(font_scale == 2 ? "Text 200%" : "Text 100%", imkit::ActionVariant::Secondary, {},
            {.theme = &theme}))
        font_scale = font_scale == 2.f ? 1.f : 2.f;
    ImGui::PopStyleVar(2);
}

void draw_preview(const Match& match, const SearchView& view, std::string_view message, const imkit::Theme& theme) {
    heading(safe_text(match.name), theme);
    const auto folder_name = utf8(view.folder.filename());
    wrapped(folder_name.empty() ? "Source file" : "Source folder · " + safe_text(folder_name), theme.semantic.text);
    if (match.path != match.name)
        wrapped(safe_text(match.path), theme.semantic.textSecondary);
    if (view.index == IndexState::partial || view.local.content.availability == "Partial index")
        wrapped("Partial index · Some sources may be missing", theme.semantic.warning);
    wrapped(message, theme.semantic.error);
    wrapped(view.local.message, theme.semantic.textSecondary);
    if (view.local.transcribing) {
        gui::draw_progress("transcript", {.state = gui::ProgressState::running, .label = "Indexing transcript",
            .count = std::nullopt}, gui::ProgressPresentation::labeled, {.theme = &theme});
    }
    if (match.evidence.empty()) {
        section("Filename match", theme);
        wrapped("No indexed passage is available for this result.", theme.semantic.textSecondary);
        return;
    }
    for (const auto& entry : match.evidence) {
        const auto* label = entry.kind == EvidenceKind::transcript ? "Transcript cue" :
            entry.kind == EvidenceKind::semantic ? "Semantic passage" : "Document excerpt";
        section(label, theme);
        if (!entry.member.empty())
            wrapped("Inside " + safe_text(entry.member), theme.semantic.text);
        wrapped(safe_text(entry.location), theme.semantic.accent);
        if (!entry.excerpt.empty())
            wrapped(safe_text(entry.excerpt), theme.semantic.text);
    }
}

} // namespace planb::app::desktop
