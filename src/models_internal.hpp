// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <planb/models.hpp>

namespace planb::llm::detail {

[[nodiscard]] std::string environment_value(const Environment& environment, std::string_view name);
[[nodiscard]] std::filesystem::path utf8_path(std::string_view value);
void validate_manifest(const ModelManifest& manifest);
[[nodiscard]] bool inside(const std::filesystem::path& parent, const std::filesystem::path& path);
[[nodiscard]] std::filesystem::path absolute_location(const std::filesystem::path& path);
[[nodiscard]] std::string cache_repository(const ModelManifest& manifest);
[[nodiscard]] std::optional<ResolvedModel> resolve_registry(const ModelManifest& manifest,
                                                           const ModelStorage& storage,
                                                           std::stop_token stop);
void check_stop(std::stop_token stop);
void verify_file(const std::filesystem::path& file, const ModelFile& expected, std::stop_token stop);
[[nodiscard]] std::vector<unsigned char> read_verified_file(const std::filesystem::path& file,
                                                           const ModelFile& expected, std::stop_token stop);

} // namespace planb::llm::detail
