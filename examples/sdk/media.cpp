// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <planb/media.h>

#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

namespace fs = std::filesystem;

std::string utf8(const fs::path& path) {
    const auto value = path.u8string();
    return {value.begin(), value.end()};
}

planb_search_utf8_view view(const std::string& value) {
    return {value.data(), value.size()};
}

void check(planb_search_status result, const char* step) {
    if (result.code != PLANB_SEARCH_OK) {
        std::cerr << step << " failed, code " << result.code << ", domain "
                  << result.domain << ", detail " << result.detail << '\n';
        throw std::runtime_error(step);
    }
}

int exercise(const fs::path& executable, const fs::path& release, const fs::path& bytes,
             const fs::path& sha256, const fs::path& model, const fs::path& tier,
             const fs::path& speech, const fs::path& directory) {
    const auto program = utf8(fs::canonical(executable));
    const auto version = utf8(release);
    const auto digest = utf8(sha256);
    const auto weights = utf8(fs::canonical(model));
    const auto canonical_source = fs::canonical(speech);
    auto source = utf8(canonical_source);
    const auto root_path = utf8(canonical_source.parent_path());
    const auto profile_path = utf8(fs::absolute(directory));
    if (tier != "tiny" && tier != "turbo")
        return 2;
    const planb_search_media_cli cli{sizeof(cli), 0, program.c_str(), version.c_str(), digest.c_str(),
                                    std::stoull(utf8(bytes))};
    planb_search_media_capability capability{sizeof(capability)};
    check(planb_search_media_probe(&cli, &capability), "probe");
    if (capability.flags != PLANB_SEARCH_MEDIA_OFFLINE_GGML_SRT)
        throw std::runtime_error("required capability unavailable");

    const auto roots = view(root_path);
    const planb_search_media_index_options options{sizeof(options), 0, profile_path.c_str(), &roots, 1,
        [](void* context, const planb_search_media_source* source) {
            const auto& expected = *static_cast<const std::string*>(context);
            return std::string_view(source->path.data, source->path.bytes) == expected &&
                   std::string_view(source->revision.data, source->revision.bytes) == "synthetic-1" ? 1 : 0;
        }, &source};
    planb_search_media_index* raw = nullptr;
    check(planb_search_media_index_open(&options, &raw), "open installed index");
    std::unique_ptr<planb_search_media_index, decltype(&planb_search_media_index_release)> index(
        raw, planb_search_media_index_release);
    const std::string revision = "synthetic-1";
    const auto model_tier = tier == "tiny" ? PLANB_SEARCH_MEDIA_WHISPER_TINY : PLANB_SEARCH_MEDIA_WHISPER_TURBO;
    const planb_search_media_request request{sizeof(request), model_tier, 300000, 0,
        {view(source), view(revision)}, weights.c_str()};
    check(planb_search_media_transcribe(index.get(), &cli, &request, nullptr), "offline transcription");
    index.reset();
    check(planb_search_media_index_open(&options, &raw), "reload transcript index");
    index.reset(raw);

    const std::string expected = "garden";
    planb_search_media_results* raw_results = nullptr;
    check(planb_search_media_query(index.get(), view(expected), 8, &raw_results), "search speech");
    std::unique_ptr<planb_search_media_results, decltype(&planb_search_media_results_release)> results(
        raw_results, planb_search_media_results_release);
    if (!planb_search_media_results_count(results.get()))
        throw std::runtime_error("expected word missing");
    planb_search_media_hit hit{sizeof(hit)};
    check(planb_search_media_results_hit(results.get(), 0, &hit), "read timestamped occurrence");
    if (std::string_view(hit.source.path.data, hit.source.path.bytes) != source ||
        hit.end_ms <= hit.start_ms || hit.end_ms > 30000)
        throw std::runtime_error("unexpected source or timestamp");
    std::cout << "Verified " << capability.release_version << " CPU "
              << utf8(tier) << " match " << hit.start_ms << "-" << hit.end_ms << " ms\n";

    check(planb_search_media_index_remove(index.get(), view(source)), "remove source from index");
    if (planb_search_media_results_hit(results.get(), 0, &hit).code != PLANB_SEARCH_ACCESS_DENIED)
        throw std::runtime_error("removed occurrence visible");
    auto alongside = canonical_source;
    alongside.replace_extension(".srt");
    if (fs::exists(alongside) || fs::exists(alongside.native() + fs::path(".local-ai-state").native()))
        throw std::runtime_error("unexpected output beside source");
    return 0;
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
        return argc == 9 ? exercise(argv[1], argv[2], argv[3], argv[4], argv[5], argv[6], argv[7], argv[8]) : 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
