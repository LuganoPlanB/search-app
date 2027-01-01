// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "models_internal.hpp"

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <set>
#include <utility>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace planb::llm {
namespace fs = std::filesystem;

namespace {

bool hexadecimal(std::string_view text, std::size_t length) {
    return text.size() == length && text.find_first_not_of("0123456789abcdef") == text.npos;
}

std::string lowercase(std::string_view text) {
    std::string result(text);
    for (auto& ch : result) {
        if (ch >= 'A' && ch <= 'Z')
            ch += 'a' - 'A';
    }
    return result;
}

bool portable_component(std::string_view text) {
    constexpr std::string_view allowed =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.";
    if (text.empty() || text.size() > 255 || text.back() == '.' ||
        text.find_first_not_of(allowed) != text.npos)
        return false;
    const auto stem = lowercase(text.substr(0, text.find('.')));
    if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul")
        return false;
    return !(stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) &&
             stem.back() >= '0' && stem.back() <= '9');
}

bool portable_path(std::string_view text) {
    while (true) {
        const auto slash = text.find('/');
        if (!portable_component(text.substr(0, slash)))
            return false;
        if (slash == text.npos)
            return true;
        text.remove_prefix(slash + 1);
    }
}

bool repository_component(std::string_view text) {
    return portable_component(text) && text.front() != '.' && text.front() != '-' &&
           text.back() != '-' && text.find("..") == text.npos && text.find("--") == text.npos;
}

bool entry_exists(const fs::path& path) {
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (error == std::errc::no_such_file_or_directory)
        return false;
    if (error)
        throw ModelError(ModelErrorCode::storage, "Cannot inspect model storage.");
    return fs::exists(status);
}

fs::path canonical_entry(const fs::path& path) {
    std::error_code error;
    auto result = fs::canonical(path, error);
    if (error)
        throw ModelError(ModelErrorCode::integrity, "Model storage entry has no readable target.");
    return result;
}

fs::path contained_entry(const fs::path& parent, const fs::path& path) {
    auto target = canonical_entry(path);
    if (!detail::inside(parent, target))
        throw ModelError(ModelErrorCode::integrity, "Model storage entry points outside its cache.");
#ifdef _WIN32
    // A case-sensitive Windows directory can contain distinct case variants.
    auto ancestor = target;
    const auto parent_depth = std::distance(parent.begin(), parent.end());
    for (auto depth = std::distance(target.begin(), target.end()); depth > parent_depth; --depth)
        ancestor = ancestor.parent_path();
    std::error_code error;
    if (ancestor != parent && (!fs::equivalent(parent, ancestor, error) || error))
        throw ModelError(ModelErrorCode::integrity, "Model storage entry points outside its cache.");
#endif
    return target;
}

fs::path cache_repository_path(const fs::path& root, const ModelManifest& manifest) {
    if (root.empty() || !entry_exists(root))
        return {};
    const auto cache = canonical_entry(root);
    const auto path = cache / detail::cache_repository(manifest);
    return entry_exists(path) ? contained_entry(cache, path) : fs::path{};
}

std::optional<ResolvedModel> snapshot(const ModelManifest& manifest, const fs::path& folder,
                                      const fs::path& boundary, ModelSource source,
                                      std::optional<std::string> revision, std::stop_token stop) {
    detail::check_stop(stop);
    if (!entry_exists(folder))
        return {};
    const auto directory = contained_entry(boundary, folder);
    std::error_code error;
    if (!fs::is_directory(directory, error) || error)
        throw ModelError(ModelErrorCode::integrity, "Model snapshot is not a readable directory.");
    ResolvedModel result{source, {}, std::move(revision)};
    result.files.reserve(manifest.files.size());
    for (const auto& file : manifest.files) {
        detail::check_stop(stop);
        const auto entry = directory / detail::utf8_path(file.name);
        if (!entry_exists(entry))
            return {};
        result.files.push_back(contained_entry(boundary, entry));
    }
    for (std::size_t index = 0; index < manifest.files.size(); ++index)
        detail::verify_file(result.files[index], manifest.files[index], stop);
    return result;
}

std::optional<ResolvedModel> previous_hub_copy(const ModelManifest& manifest, const fs::path& repo,
                                               std::stop_token stop) {
    if (manifest.files.size() == 1) {
        // A blob filename is only a candidate, even when it contains the expected SHA-256.
        const auto blob = repo / "blobs" / manifest.files.front().sha256;
        if (entry_exists(blob)) {
            try {
                auto path = contained_entry(repo, blob);
                detail::verify_file(path, manifest.files.front(), stop);
                return ResolvedModel{ModelSource::hub_blob, {std::move(path)}, {}};
            } catch (const ModelError& error) {
                if (error.code() != ModelErrorCode::integrity)
                    throw;
            }
        }
    }
    const auto snapshots = repo / "snapshots";
    if (!entry_exists(snapshots))
        return {};
    const auto directory = contained_entry(repo, snapshots);
    std::vector<std::string> revisions;
    std::error_code error;
    for (fs::directory_iterator entry(directory, error), end; !error && entry != end;
         entry.increment(error)) {
        detail::check_stop(stop);
        const auto text = entry->path().filename().u8string();
        const std::string revision(text.begin(), text.end());
        if (hexadecimal(revision, 40) && revision != manifest.revision)
            revisions.push_back(revision);
    }
    if (error)
        throw ModelError(ModelErrorCode::storage, "Cannot read cached model revisions.");
    std::ranges::sort(revisions);
    for (const auto& revision : revisions) {
        try {
            if (auto match = snapshot(manifest, directory / revision, repo,
                                      ModelSource::hub_snapshot, revision, stop))
                return match;
        } catch (const ModelError& failure) {
            if (failure.code() != ModelErrorCode::integrity)
                throw;
        }
    }
    return {};
}

fs::path location(const fs::path& override, const fs::path& base, const fs::path& suffix) {
    if (!override.empty())
        return override;
    return base.empty() ? fs::path{} : base / suffix;
}

} // namespace

namespace detail {

std::string environment_value(const Environment& environment, std::string_view name) {
    if (environment)
        return environment(name);
#ifdef _WIN32
    const std::wstring key(name.begin(), name.end());
    auto capacity = GetEnvironmentVariableW(key.c_str(), nullptr, 0);
    while (capacity != 0) {
        std::wstring value(capacity, L'\0');
        const auto length = GetEnvironmentVariableW(key.c_str(), value.data(), capacity);
        if (length < capacity) {
            value.resize(length);
            const auto utf8 = fs::path(value).u8string();
            return {utf8.begin(), utf8.end()};
        }
        capacity = length;
    }
    return {};
#else
    const auto* value = std::getenv(std::string(name).c_str());
    return value ? value : "";
#endif
}

fs::path utf8_path(std::string_view value) {
    return fs::path(std::u8string(value.begin(), value.end()));
}

void validate_manifest(const ModelManifest& manifest) {
    const std::string_view repository = manifest.repository;
    const auto slash = repository.find('/');
    if (slash == repository.npos || repository.size() > 246 ||
        !repository_component(repository.substr(0, slash)) ||
        !repository_component(repository.substr(slash + 1)) || !hexadecimal(manifest.revision, 40) ||
        manifest.files.empty())
        throw ModelError(ModelErrorCode::invalid_manifest, "Model manifest requires an immutable repository revision and a file set.");

    std::set<std::string> names;
    for (const auto& file : manifest.files) {
        if (!portable_path(file.name) || !hexadecimal(file.sha256, 64) ||
            !names.insert(lowercase(file.name)).second)
            throw ModelError(ModelErrorCode::invalid_manifest, "Model manifest has an invalid or duplicate file identity.");
    }
    for (const auto& name : names) {
        for (auto slash = name.find('/'); slash != name.npos; slash = name.find('/', slash + 1)) {
            if (names.contains(name.substr(0, slash)))
                throw ModelError(ModelErrorCode::invalid_manifest, "Model manifest uses a file as a directory.");
        }
    }
}

bool inside(const fs::path& parent, const fs::path& path) {
    auto child_part = path.begin();
    for (const auto& part : parent) {
        if (child_part == path.end())
            return false;
#ifdef _WIN32
        if (CompareStringOrdinal(part.c_str(), -1, child_part->c_str(), -1, TRUE) != CSTR_EQUAL)
#else
        if (part != *child_part)
#endif
            return false;
        ++child_part;
    }
    return true;
}

std::string cache_repository(const ModelManifest& manifest) {
    auto name = manifest.repository;
    name.replace(name.find('/'), 1, "--");
    return "models--" + name;
}

fs::path absolute_location(const fs::path& path) {
    std::error_code error;
    auto absolute = fs::absolute(path, error);
    if (!error)
        absolute = fs::weakly_canonical(absolute, error);
    if (error)
        throw ModelError(ModelErrorCode::storage, "Cannot inspect the model storage path.");
    return absolute;
}

std::optional<ResolvedModel> resolve_registry(const ModelManifest& manifest, const ModelStorage& storage,
                                              std::stop_token stop) {
    if (const auto repo = cache_repository_path(storage.registry, manifest); !repo.empty())
        return snapshot(manifest, repo / "snapshots" / manifest.revision, repo,
                        ModelSource::registry, manifest.revision, stop);
    return {};
}

void check_stop(std::stop_token stop) {
    if (stop.stop_requested())
        throw ModelError(ModelErrorCode::cancelled, "Model operation cancelled.");
}

} // namespace detail

ModelStorage model_storage(const ModelStorage& overrides, const Environment& environment) {
    const auto read = [&](std::string_view key) {
        return detail::utf8_path(detail::environment_value(environment, key));
    };
#ifdef _WIN32
    auto home = read("USERPROFILE");
    if (home.empty()) {
        home = read("HOMEDRIVE");
        home += read("HOMEPATH").native();
    }
    auto data = read("LOCALAPPDATA");
    if (data.empty() && !home.empty())
        data = home / "AppData" / "Local";
#else
    const auto home = read("HOME");
    auto data = read("XDG_DATA_HOME");
    if (data.empty() && !home.empty())
        data = home / ".local" / "share";
#endif
    auto hub = overrides.hub;
    if (hub.empty())
        hub = read("HF_HUB_CACHE");
    if (hub.empty())
        hub = read("HUGGINGFACE_HUB_CACHE");
    if (hub.empty())
        hub = location({}, read("HF_HOME"), "hub");
    if (hub.empty() && !home.empty())
        hub = home / ".cache" / "huggingface" / "hub";
    return {location(overrides.registry, data, "local-ai/models"), std::move(hub),
            location(overrides.compiled, data, "local-ai/compiled")};
}

fs::path compiled_cache(const ModelStorage& storage, std::string_view provider) {
    if (storage.compiled.empty() || !portable_component(provider))
        throw ModelError(ModelErrorCode::storage, "Specify a compiled state directory and a portable provider name.");
    std::error_code error;
    const auto compiled = detail::absolute_location(storage.compiled);
    const auto path = fs::weakly_canonical(compiled / detail::utf8_path(provider), error);
    if (error || path == compiled || !detail::inside(compiled, path))
        throw ModelError(ModelErrorCode::storage, "Provider path escapes compiled model state.");
    for (const auto& root : {storage.registry, storage.hub}) {
        if (root.empty())
            continue;
        const auto weights = detail::absolute_location(root);
        if (detail::inside(weights, compiled) || detail::inside(compiled, weights) ||
            detail::inside(weights, path) || detail::inside(path, weights))
            throw ModelError(ModelErrorCode::storage, "Compiled model state and shared weights require separate directories.");
    }
    return path;
}

ResolvedModel resolve_model(const ModelManifest& manifest, const ModelStorage& storage,
                            const fs::path& path_override, std::stop_token stop) {
    detail::validate_manifest(manifest);
    detail::check_stop(stop);
    if (!path_override.empty()) {
        if (entry_exists(path_override)) {
            auto path = canonical_entry(path_override);
            std::error_code error;
            if (fs::is_directory(path, error) && !error) {
                if (auto match = snapshot(manifest, path, path, ModelSource::explicit_path, {}, stop))
                    return std::move(*match);
            } else if (manifest.files.size() == 1) {
                detail::verify_file(path, manifest.files.front(), stop);
                return {ModelSource::explicit_path, {std::move(path)}, {}};
            }
        }
        throw ModelError(ModelErrorCode::cache_miss, "Explicit model path lacks the pinned file set. Select its verified file or directory.");
    }

    if (auto match = detail::resolve_registry(manifest, storage, stop))
        return std::move(*match);
    if (const auto repo = cache_repository_path(storage.hub, manifest); !repo.empty()) {
        if (auto match = snapshot(manifest, repo / "snapshots" / manifest.revision, repo,
                                  ModelSource::hub_snapshot, manifest.revision, stop))
            return std::move(*match);
        if (auto match = previous_hub_copy(manifest, repo, stop))
            return std::move(*match);
    }
    throw ModelError(ModelErrorCode::cache_miss, "Local model cache miss. Select a verified file set or import the pinned model.");
}

} // namespace planb::llm
