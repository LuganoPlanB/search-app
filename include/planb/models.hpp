// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace planb::llm {

struct ModelFile {
    std::string name;  // Portable relative path, with '/' as the separator.
    std::uint64_t bytes;
    std::string sha256;  // 64 lowercase hexadecimal digits.
};

struct ModelManifest {
    std::string repository;  // Hugging Face owner/name.
    std::string revision;    // Full 40-digit lowercase commit ID.
    std::vector<ModelFile> files;
    std::string notice;      // License and attribution text required for new installs.
};

struct ModelStorage {
    std::filesystem::path registry;
    std::filesystem::path hub;
    std::filesystem::path compiled;
};

// An empty or omitted override selects the documented default. Injected environment
// values are UTF-8. An empty environment callback reads the process environment.
using Environment = std::function<std::string(std::string_view)>;
[[nodiscard]] ModelStorage model_storage(const ModelStorage& overrides = {},
                                         const Environment& environment = {});
[[nodiscard]] std::filesystem::path compiled_cache(const ModelStorage& storage,
                                                  std::string_view provider);

enum class ModelErrorCode {
    invalid_manifest, cache_miss, integrity, storage, cancelled, consent_required, offline, network
};

class ModelError : public std::runtime_error {
public:
    ModelError(ModelErrorCode code, const char* message) : std::runtime_error(message), code_(code) {}
    [[nodiscard]] ModelErrorCode code() const noexcept { return code_; }

private:
    ModelErrorCode code_;
};

enum class ModelSource { explicit_path, registry, hub_snapshot, hub_blob };

struct ResolvedModel {
    ModelSource source;
    std::vector<std::filesystem::path> files;  // Canonical paths in manifest order.
    std::optional<std::string> snapshot_revision;
};

// Read-only and offline. A file override is valid for a single-file manifest.
// A directory override must contain the entire file set.
[[nodiscard]] ResolvedModel resolve_model(const ModelManifest& manifest, const ModelStorage& storage,
                                          const std::filesystem::path& path_override = {},
                                          std::stop_token stop = {});

enum class InstallPhase { waiting, transferring, verifying, ready };

struct InstallProgress {
    InstallPhase phase;
    std::uint64_t bytes;
    std::uint64_t total_bytes;
};

struct ModelInstallOptions {
    std::stop_token stop;
    std::function<void(InstallProgress)> progress;
};

// Import copies a complete verified selection into a new shared snapshot.
[[nodiscard]] ResolvedModel import_model(const ModelManifest& manifest, const ModelStorage& storage,
                                         const std::filesystem::path& source,
                                         const ModelInstallOptions& options = {});

enum class DownloadConsent { withheld, granted };

struct ModelAcquisitionOptions {
    DownloadConsent consent = DownloadConsent::withheld;
    bool offline = false;
    std::string bearer_token;
    ModelInstallOptions install;
};

// Acquisition first tries local resolution. A network miss requires consent and
// an online environment. The SDK's HTTPS transport is available on Windows.
[[nodiscard]] ResolvedModel acquire_model(const ModelManifest& manifest, const ModelStorage& storage,
                                          const ModelAcquisitionOptions& options = {});

} // namespace planb::llm
