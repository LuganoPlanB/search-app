// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <planb/media.h>
#include <planb/search.h>

#include <filesystem>
#include <iostream>

namespace fs = std::filesystem;

int exercise(const fs::path& test, const fs::path& directory) {
    const auto path = (fs::absolute(directory) / "absent optional pack" / "local-ai-transcribe").u8string();
    const auto name = reinterpret_cast<const char*>(path.c_str());
    const char digest[] = "0000000000000000000000000000000000000000000000000000000000000000";
    planb_search_media_cli cli{sizeof(cli), 0, name, "3.7.2", digest, 1};
    planb_search_media_capability capability{sizeof(capability)};
    if (test == "missing") {
        const auto status = planb_search_media_probe(&cli, &capability);
        if (status.code != PLANB_SEARCH_UNSUPPORTED || status.domain != PLANB_SEARCH_DOMAIN_MEDIA ||
            status.detail != PLANB_SEARCH_MEDIA_CLI_MISSING || capability.flags)
            return 1;
    } else if (test == "malformed") {
        cli.sha256 = "ab";
        if (planb_search_media_probe(&cli, &capability).code != PLANB_SEARCH_INVALID_ARGUMENT ||
            capability.flags)
            return 1;
        const planb_search_engine_options invalid{sizeof(invalid), PLANB_SEARCH_ABI_VERSION, 0, 1};
        planb_search_engine* engine = nullptr;
        if (planb_search_engine_open(&invalid, &engine).code != PLANB_SEARCH_INVALID_ARGUMENT || engine)
            return 1;
    } else {
        return 2;
    }

    const planb_search_engine_options valid{sizeof(valid), PLANB_SEARCH_ABI_VERSION, PLANB_SEARCH_CAP_FOLDER, 0};
    planb_search_engine* engine = nullptr;
    const auto status = planb_search_engine_open(&valid, &engine);
    const bool opened = status.code == PLANB_SEARCH_OK && engine;
    planb_search_engine_release(engine);
    return opened ? 0 : 1;
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
        return argc == 3 ? exercise(argv[1], argv[2]) : 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
