// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <planb/media.h>
#include <planb/models.hpp>

#include <chrono>
#include <memory>

namespace planb::media {

namespace fs = std::filesystem;

struct ProcessOutput {
    uint32_t exit_code = 0;
    std::string text;
};
constexpr uint64_t transcript_limit = 2 * 1024 * 1024;
bool valid_utf8(std::string_view value);
planb_search_status verify_cli(const planb_search_media_cli& cli, std::stop_token stop,
                               fs::path& executable);
bool local_path(const fs::path& path);

struct Cue {
    uint64_t start_ms;
    uint64_t end_ms;
    std::string text;
};
std::optional<std::vector<Cue>> parse_srt(std::string_view input);

// Capture stdout and stderr together with a fixed memory bound.
planb_search_status run_process(const fs::path& executable,
    const std::vector<fs::path::string_type>& arguments, const fs::path& directory,
    std::chrono::milliseconds timeout, std::stop_token stop, ProcessOutput& out);

struct Source {
    fs::path path;
    std::string revision;
};

struct JobRequest {
    Source source;
    fs::path private_root;
    std::vector<fs::path> watched_roots;
    std::function<bool(const Source&)> allow;
    llm::ModelStorage storage;
    fs::path model_override;
};

struct Job {
    Job() = default;
    Job(const Job&) = delete;
    Job& operator=(const Job&) = delete;
    ~Job();

    Source source;
    std::string stamp;
    fs::path model;
    fs::path directory;
};

const llm::ModelManifest& whisper_model(bool tiny);
// The manifest is selected by the SDK. No acquisition path is available here.
planb_search_status prepare_job(const JobRequest& request, const llm::ModelManifest& manifest,
                               std::stop_token stop, std::unique_ptr<Job>& out);
// Repeat immediately before dispatch and bind access to the prepared version.
planb_search_status check_access(const JobRequest& request, const Job& job);
// Returns the stable identity and change metadata of a currently readable file.
std::string source_stamp(const fs::path& path);

// Production and synthetic tests use the same path from model resolution to publication.
planb_search_status transcribe(planb_search_media_index& index, const planb_search_media_cli& cli,
    const planb_search_media_request& request, const llm::ModelManifest& manifest, std::stop_token stop);

} // namespace planb::media
