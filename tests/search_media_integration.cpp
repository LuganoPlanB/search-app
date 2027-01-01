// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "media.hpp"

#include <atomic>
#include <fstream>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {

namespace fs = std::filesystem;
namespace media = planb::media;
using namespace std::chrono_literals;

using Index = std::unique_ptr<planb_search_media_index, decltype(&planb_search_media_index_release)>;
using Results = std::unique_ptr<planb_search_media_results, decltype(&planb_search_media_results_release)>;

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

std::string utf8(const fs::path& path) {
    const auto value = path.u8string();
    return {value.begin(), value.end()};
}

planb_search_utf8_view view(std::string_view value) {
    return {value.data(), value.size()};
}

std::string_view text(planb_search_utf8_view value) {
    return {value.data, value.bytes};
}

struct Suite {
    fs::path work;
    fs::path media_root;
    fs::path profile;
    std::string model_path;
    std::atomic<bool> allowed{true};
    planb::llm::ModelManifest manifest{
        "unit/fixture", "1111111111111111111111111111111111111111",
        {{"model.bin", 3, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"}},
        "Synthetic model fixture."};

    explicit Suite(const fs::path& work)
        : work(work), media_root(work / "watched media"), profile(work / "private index"),
          model_path(utf8(work / "shared model.bin")) {
        fs::remove_all(work);
        fs::create_directories(media_root);
        std::ofstream(fs::path(work / "shared model.bin"), std::ios::binary) << "abc";
    }

    Index open() {
        const auto root = utf8(media_root);
        const auto directory = utf8(profile);
        const auto roots = view(root);
        const planb_search_media_index_options options{sizeof(options), 0, directory.c_str(), &roots, 1,
            [](void* context, const planb_search_media_source*) {
                return static_cast<std::atomic<bool>*>(context)->load() ? 1 : 0;
            }, &allowed};
        planb_search_media_index* raw = nullptr;
        const auto result = planb_search_media_index_open(&options, &raw);
        require(result.code == PLANB_SEARCH_OK && raw, "media index open failed");
        return {raw, planb_search_media_index_release};
    }

    fs::path make_media(const fs::path& parent) const {
        const auto directory = media_root / parent;
        fs::create_directories(directory);
        const auto path = directory / u8"same caf\u00e9.wav";
        std::ofstream(path, std::ios::binary) << "synthetic input";
        return path;
    }

    planb_search_status run(planb_search_media_index& index, const planb_search_media_cli& cli,
        const fs::path& path, std::stop_token stop = {}, uint32_t timeout = 5000) const {
        const auto name = utf8(path);
        const planb_search_media_request request{sizeof(request), PLANB_SEARCH_MEDIA_WHISPER_TINY,
            timeout, 0, {view(name), view("revision-1")}, model_path.c_str()};
        return media::transcribe(index, cli, request, manifest, stop);
    }
};

Results query(planb_search_media_index& index, std::string_view needle, size_t count) {
    planb_search_media_results* raw = nullptr;
    const auto result = planb_search_media_query(&index, view(needle), PLANB_SEARCH_MEDIA_MAX_RESULTS, &raw);
    Results results(raw, planb_search_media_results_release);
    require(result.code == PLANB_SEARCH_OK && results, "media query failed");
    require(planb_search_media_results_count(results.get()) == count, "unexpected indexed cue count");
    return results;
}

void no_job_directories(const fs::path& profile) {
    for (const auto& entry : fs::directory_iterator(profile))
        require(!entry.is_directory(), "job directory retained");
}

fs::path running_job(const fs::path& profile) {
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (std::chrono::steady_clock::now() < deadline) {
        for (const auto& entry : fs::directory_iterator(profile)) {
            std::error_code error;
            if (fs::exists(entry.path() / "started", error))
                return entry.path();
        }
        std::this_thread::sleep_for(5ms);
    }
    throw std::runtime_error("controlled process did not reach its start gate");
}

template<typename Action>
planb_search_status hold_job(Suite& suite, planb_search_media_index& index, const planb_search_media_cli& cli,
    const fs::path& path, Action action) {
    std::packaged_task<planb_search_status(std::stop_token)> run([&](std::stop_token stop) {
        return suite.run(index, cli, path, stop);
    });
    auto result = run.get_future();
    std::jthread worker(std::move(run));
    const auto gate = running_job(suite.profile);
    action(gate, worker.get_stop_source());
    worker.join();
    require(!fs::exists(gate), "held job was not cleaned up");
    return result.get();
}

void integration(const fs::path& directory, const planb_search_media_cli& cli) {
    Suite suite(directory);
    auto index = suite.open();
    auto held = suite.make_media("hold");
    auto second = suite.make_media("second & co");
    const auto done = hold_job(suite, *index, cli, held, [&](const fs::path& gate, const auto&) {
        query(*index, "interrupted", 0);
        require(suite.run(*index, cli, held).code == PLANB_SEARCH_BUSY, "same source not serialized");
        require(suite.run(*index, cli, second).code == PLANB_SEARCH_OK, "same basename job failed");
        query(*index, "SEARCHABLE caf\xc3\xa9", 1);
        std::ofstream(gate / "finish") << "1";
    });
    require(done.code == PLANB_SEARCH_OK, "held job did not publish");
    auto results = query(*index, "searchable caf\xc3\xa9", 2);
    planb_search_media_hit hit{sizeof(hit)};
    require(planb_search_media_results_hit(results.get(), 0, &hit).code == PLANB_SEARCH_OK &&
        hit.start_ms == 123 && hit.end_ms == 2456 && text(hit.source.path) == utf8(fs::canonical(held)) &&
        text(hit.source.revision) == "revision-1" && text(hit.text) == "Searchable caf\xc3\xa9\nsecond line",
        "cue did not preserve source, text or timestamps");
    auto later = query(*index, "another cue", 2);
    require(planb_search_media_results_hit(later.get(), 0, &hit).code == PLANB_SEARCH_OK &&
        hit.start_ms == 90002456 && hit.end_ms == 90003000, "timestamp over 24 hours");
    later.reset();
    suite.allowed = false;
    require(planb_search_media_results_hit(results.get(), 0, &hit).code == PLANB_SEARCH_ACCESS_DENIED &&
            !hit.text.data, "revoked access exposed a held hit");
    query(*index, "searchable", 0);
    suite.allowed = true;
    results.reset();
    index.reset();
    index = suite.open();

    results = query(*index, "searchable", 2);
    fs::remove(held);
    require(planb_search_media_results_hit(results.get(), 0, &hit).code == PLANB_SEARCH_ACCESS_DENIED,
            "deleted media still returned an indexed cue");
    query(*index, "searchable", 1);
    const auto held_path = utf8(held);
    require(planb_search_media_index_remove(index.get(), view(held_path)).code == PLANB_SEARCH_OK,
            "failed to remove deleted source from index");
    results.reset();
    // Replace the other file without relying on the resolution of mtime alone.
    const auto replacement = second.parent_path() / "replacement.wav";
    std::ofstream(replacement, std::ios::binary) << "different source";
    fs::remove(second);
    fs::rename(replacement, second);
    query(*index, "searchable", 0);
    require(suite.run(*index, cli, second).code == PLANB_SEARCH_OK, "new source version did not publish");
    auto replaced_results = query(*index, "searchable", 1);
    const auto second_path = utf8(second);
    require(planb_search_media_index_remove(index.get(), view(second_path)).code == PLANB_SEARCH_OK,
            "existing source invalidation");
    require(planb_search_media_results_hit(replaced_results.get(), 0, &hit).code == PLANB_SEARCH_ACCESS_DENIED,
            "removed index entry still returned by prior query");
    replaced_results.reset();
    index.reset();
    index = suite.open();
    query(*index, "searchable", 0);
    no_job_directories(suite.profile);
    require(!fs::exists(held.parent_path() / held.filename().replace_extension(".srt")) &&
            !fs::exists(second.parent_path() / second.filename().replace_extension(".srt")),
            "wrote beside source");
}

void failures(const fs::path& directory, const planb_search_media_cli& cli) {
    Suite suite(directory);
    auto index = suite.open();
    const auto hold = suite.make_media("hold");
    const auto held_path = utf8(hold);
    const planb_search_media_request request{sizeof(request), PLANB_SEARCH_MEDIA_WHISPER_TINY,
        5000, 0, {view(held_path), view("revision-1")}, nullptr};
    auto missing = cli;
    const auto missing_path = utf8(directory / "missing-cli");
    missing.path = missing_path.c_str();
    auto result = planb_search_media_transcribe(index.get(), &missing, &request, nullptr);
    require(result.detail == PLANB_SEARCH_MEDIA_CLI_MISSING, "missing binary did not stop dispatch");
    result = planb_search_media_transcribe(index.get(), &cli, &request, nullptr);
    require(result.detail == PLANB_SEARCH_MEDIA_MODEL_MISSING, "offline miss did not stop dispatch");

    require(suite.run(*index, cli, suite.make_media("silence")).detail == PLANB_SEARCH_MEDIA_PROCESS_FAILED,
            "silence was published");
    require(suite.run(*index, cli, suite.make_media("partial")).detail == PLANB_SEARCH_MEDIA_TRANSCRIPT_INVALID,
            "checkpointed partial SRT was published");
    require(suite.run(*index, cli, suite.make_media("bad")).detail == PLANB_SEARCH_MEDIA_TRANSCRIPT_INVALID,
            "malformed timestamp was published");
    require(suite.run(*index, cli, suite.make_media("exit130")).code == PLANB_SEARCH_CANCELLED,
            "CLI status 130 did not map to cancellation");
    require(suite.run(*index, cli, hold, {}, 100).code == PLANB_SEARCH_TIMED_OUT, "timeout ignored");

    result = hold_job(suite, *index, cli, hold, [&](const fs::path&, std::stop_source stop) {
        query(*index, "interrupted", 0);
        stop.request_stop();
    });
    require(result.code == PLANB_SEARCH_CANCELLED, "active process did not cancel");
    result = hold_job(suite, *index, cli, hold, [&](const fs::path& gate, const auto&) {
        require(planb_search_media_index_remove(index.get(), view(held_path)).code == PLANB_SEARCH_OK,
                "in-flight invalidate failed");
        std::ofstream(gate / "finish") << "1";
    });
    require(result.code == PLANB_SEARCH_CANCELLED && result.detail == PLANB_SEARCH_MEDIA_SOURCE_CHANGED,
            "in-flight removal did not block publication");
    result = hold_job(suite, *index, cli, hold, [&](const fs::path& gate, const auto&) {
        suite.allowed = false;
        std::ofstream(gate / "finish") << "1";
    });
    require(result.code == PLANB_SEARCH_ACCESS_DENIED && result.detail == PLANB_SEARCH_MEDIA_SOURCE_CHANGED,
            "access revoked during execution still published");
    suite.allowed = true;
    query(*index, "interrupted", 0);
    query(*index, "searchable", 0);
    no_job_directories(suite.profile);
    require(!fs::exists(suite.profile / "transcripts.v1"), "failed jobs wrote index snapshot");
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 6)
            return 2;
        const planb_search_media_cli cli{sizeof(cli), 0, argv[2], "3.0.0-fixture", argv[4], std::stoull(argv[3])};
        if (std::string_view(argv[1]) == "integration")
            integration(fs::absolute(argv[5]), cli);
        else if (std::string_view(argv[1]) == "failures")
            failures(fs::absolute(argv[5]), cli);
        else
            return 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
