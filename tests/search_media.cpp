// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "media.hpp"

#include <condition_variable>
#include <fstream>
#include <future>
#include <iostream>
#include <stdexcept>

namespace {

namespace fs = std::filesystem;
namespace media = planb::media;

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

void probe(const fs::path& directory, const char* extension, uint64_t bytes, const char* digest) {
    for (const auto* mode : {"production", "preview", "missing", "overflow", "mismatch"}) {
        const std::string_view name(mode);
        const auto basename = (name == "mismatch" ? "production" : mode) + std::string(extension);
        const auto native = (directory / basename).u8string();
        const std::string executable(native.begin(), native.end());
        const auto* sha256 = name == "mismatch" ?
            "0000000000000000000000000000000000000000000000000000000000000000" : digest;
        const planb_search_media_cli cli{sizeof(cli), 0, executable.c_str(), "3.0.0-fixture", sha256, bytes};
        planb_search_media_capability capability{sizeof(capability)};
        const auto result = planb_search_media_probe(&cli, &capability);
        if (name == "production") {
            require(result.code == PLANB_SEARCH_OK &&
                capability.flags == PLANB_SEARCH_MEDIA_OFFLINE_GGML_SRT &&
                std::string_view(capability.release_version) == cli.release_version, "production capability");
            continue;
        }
        require(result.domain == PLANB_SEARCH_DOMAIN_MEDIA && !capability.flags &&
                !*capability.release_version, "failed probe returned capability");
        if (name == "preview")
            require(result.detail == PLANB_SEARCH_MEDIA_CLI_INCOMPATIBLE, "preview rejected");
        if (name == "missing")
            require(result.detail == PLANB_SEARCH_MEDIA_CLI_MISSING, "missing executable");
        if (name == "overflow")
            require(result.detail == PLANB_SEARCH_MEDIA_OUTPUT_LIMIT, "output bound");
        if (name == "mismatch")
            require(result.detail == PLANB_SEARCH_MEDIA_CLI_IDENTITY, "wrong executable digest");
    }
}

void jobs(const fs::path& directory) {
    fs::remove_all(directory);
    const auto root = directory / "watched";
    const auto private_root = directory / "private";
    const auto first = root / "1" / u8"same caf\u00e9.wav";
    const auto second = root / "2" / first.filename();
    fs::create_directories(first.parent_path());
    fs::create_directories(second.parent_path());
    fs::create_directories(private_root);
    std::ofstream(first) << "fixture";
    std::ofstream(second) << "fixture";

    media::JobRequest request{{first, "revision-1"}, private_root, {root},
                              [](const auto&) { return true; },
                              {directory / "registry", directory / "hub", directory / "compiled"}, {}};
    using planb::llm::ModelManifest;
    const ModelManifest synthetic{
        "unit/fixture", "1111111111111111111111111111111111111111",
        {{"model.bin", 3, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"}},
        "Synthetic model fixture; no real inference."};
    std::unique_ptr<media::Job> job;
    const auto miss = media::prepare_job(request, media::whisper_model(false), {}, job);
    require(miss.detail == PLANB_SEARCH_MEDIA_MODEL_MISSING && !job &&
            fs::is_empty(private_root) && !fs::exists(request.storage.hub) &&
            !fs::exists(request.storage.registry), "offline miss created files or a job");

    request.model_override = directory / "bad.bin";
    std::ofstream(request.model_override) << "def";
    const auto corrupt = media::prepare_job(request, synthetic, {}, job);
    require(corrupt.detail == PLANB_SEARCH_MEDIA_MODEL_INVALID && !job &&
            fs::is_empty(private_root), "corrupt model accepted");

    const auto snapshot = request.storage.hub / "models--unit--fixture" / "snapshots" /
                          synthetic.revision / "model.bin";
    fs::create_directories(snapshot.parent_path());
    std::ofstream(snapshot, std::ios::binary) << "abc";
    request.model_override.clear();

    auto other = request;
    other.source.path = second;
    std::mutex start_mutex;
    std::condition_variable start;
    int arrived = 0;
    const auto both_started = [&](const auto&) {
        std::unique_lock lock(start_mutex);
        ++arrived;
        start.notify_all();
        return start.wait_for(lock, std::chrono::seconds(3), [&] { return arrived >= 2; });
    };
    request.allow = both_started;
    other.allow = both_started;
    auto first_result = std::async(std::launch::async, [&] {
        return media::prepare_job(request, synthetic, {}, job);
    });
    std::unique_ptr<media::Job> other_job;
    const auto second_result = media::prepare_job(other, synthetic, {}, other_job);
    require(first_result.get().code == PLANB_SEARCH_OK && second_result.code == PLANB_SEARCH_OK &&
            arrived == 4,
            "concurrent job preparation failed");
    require(job->source.path.filename() == other_job->source.path.filename() &&
            job->directory != other_job->directory && job->directory.parent_path() == fs::canonical(private_root) &&
            job->model == fs::canonical(snapshot) && job->model == other_job->model,
            "equal basenames collided or model copied");
#ifndef _WIN32
    require((fs::status(job->directory).permissions() & (fs::perms::group_all | fs::perms::others_all)) ==
            fs::perms::none, "private directory permits other users");
#endif
    other.source = {first, "revision-2"};
    other.allow = [](const auto&) { return true; };
    auto prior = std::move(other_job);
    require(media::prepare_job(other, synthetic, {}, other_job).code == PLANB_SEARCH_OK &&
            job->directory != other_job->directory && other_job->source.revision == "revision-2",
            "same source different revision collided");

    bool granted = true;
    request.allow = [&](const auto&) { return granted; };
    auto discovered = std::move(job);
    require(media::prepare_job(request, synthetic, {}, job).code == PLANB_SEARCH_OK, "initial access");
    granted = false;
    require(media::check_access(request, *job).code == PLANB_SEARCH_ACCESS_DENIED,
            "revoked access at dispatch was accepted");
#ifndef _WIN32
    granted = true;
    fs::permissions(first, fs::perms::none);
    const auto os_denied = media::check_access(request, *job);
    fs::permissions(first, fs::perms::owner_read | fs::perms::owner_write);
    require(os_denied.code == PLANB_SEARCH_ACCESS_DENIED, "OS read denial ignored at dispatch");
    granted = false;
#endif
    job.reset();
    require(media::prepare_job(request, synthetic, {}, job).code == PLANB_SEARCH_ACCESS_DENIED && !job,
            "revoked source was prepared");
    unsigned access_checks = 0;
    request.allow = [&](const auto&) { return ++access_checks == 1; };
    require(media::prepare_job(request, synthetic, {}, job).code == PLANB_SEARCH_ACCESS_DENIED &&
            !job && access_checks == 2, "authority revoked during preparation");
    other.private_root = root;
    require(media::prepare_job(other, synthetic, {}, job).code == PLANB_SEARCH_INVALID_ARGUMENT,
            "watched directory accepted for job output");
    other.private_root = private_root;
    std::stop_source stop;
    stop.request_stop();
    require(media::prepare_job(other, synthetic, stop.get_token(), job).code == PLANB_SEARCH_CANCELLED,
            "cancelled job was prepared");
    prior.reset();
    other_job.reset();
    discovered.reset();
    require(fs::is_empty(private_root), "job directories remained after release");
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 6 && std::string_view(argv[1]) == "probe")
            probe(fs::absolute(argv[2]), argv[3], std::stoull(argv[4]), argv[5]);
        else if (argc == 3 && std::string_view(argv[1]) == "job")
            jobs(fs::absolute(argv[2]));
        else
            return 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
