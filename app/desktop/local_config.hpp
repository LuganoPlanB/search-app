// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include <planb/llm.h>

namespace planb::app::desktop {

enum class ModelChoice { off, automatic, pinned, alternative, tiny = alternative };

struct QualifiedArtifact {
    std::string path;
    std::string bytes;
    std::string digest;
};

struct LocalSettings {
    bool hardware = false;
    ModelChoice embedding = ModelChoice::off;
    ModelChoice reranking = ModelChoice::off;
    ModelChoice filters = ModelChoice::off;
    ModelChoice speech = ModelChoice::off;
    std::string recoll_bundle;
    std::string runtime;
    std::string embedding_directory;
    std::string reranker_directory;
    std::string filter_model;
    std::string speech_model;
    std::array<QualifiedArtifact, 2> providers;
    QualifiedArtifact transcribe;
    std::string transcribe_version;
    bool experimental_gpu = false;
    std::string openvino_runtime;
    std::string experimental_embedding_directory;
    std::string experimental_reranker_directory;
};

inline planb_llm_mode experimental_mode(const LocalSettings& values) noexcept {
    return values.experimental_gpu ? PLANB_LLM_OPENVINO_GPU : PLANB_LLM_OPENVINO_NPU;
}

LocalSettings read_settings(const std::filesystem::path& private_base);
void write_settings(const std::filesystem::path& private_base, const LocalSettings& values);
std::string validate_settings(const LocalSettings& values);
std::optional<uint64_t> artifact_size(const QualifiedArtifact& artifact);
std::filesystem::path private_scope(const std::filesystem::path& base, const std::filesystem::path& root);
std::optional<std::filesystem::path> selected_file(const std::filesystem::path& root, std::u16string_view locator);

using FileLauncher = std::function<bool(const std::filesystem::path&)>;
FileLauncher system_launcher();
bool open_selected(const std::filesystem::path& root, std::u16string_view locator, const FileLauncher& launch);
bool supported_media(const std::filesystem::path& path);
std::string safe_text(std::string_view input, size_t max_bytes = 4096);

} // namespace planb::app::desktop
