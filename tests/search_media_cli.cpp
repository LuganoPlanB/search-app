// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <cstdlib>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;

int make_transcript(int argc, const fs::path* args) {
    if (argc != 11 || !args[1].is_absolute() || args[2] != "--offline" || args[3] != "--model" ||
        !args[4].is_absolute() || args[5] != "--format" || args[6] != "srt" ||
        args[7] != "--output-dir" || !args[8].is_absolute() || args[9] != "--device" || args[10] != "CPU" ||
        !fs::equivalent(args[8], fs::current_path()) || args[8] == args[1].parent_path() ||
        std::cin.peek() != std::char_traits<char>::eof())
        return 4;
    std::ifstream model(args[4], std::ios::binary);
    std::ifstream media(args[1], std::ios::binary);
    if (!media || model.get() != 'a' || model.get() != 'b' || model.get() != 'c' || model.get() != EOF)
        return 5;

    const auto mode = args[1].parent_path().filename();
    if (mode == "silence") {
        std::cerr << "No speech detected.\n";
        return 2;
    }

    auto output = args[8] / args[1].filename();
    output.replace_extension(".srt");
    auto state = output;
    state += ".local-ai-state";
    if (mode == "bad") {
        std::ofstream(output, std::ios::binary) << "1\n00:00:00,300 --> 00:00:00,100\nSearchable\n\n";
        return 0;
    }
    if (mode == "exit130" || mode == "partial" || mode == "hold") {
        std::ofstream(output, std::ios::binary) << "1\n00:00:00,100 --> 00:00:00,200\nInterrupted secret\n\n";
        std::ofstream(state) << "partial";
        if (mode != "hold")
            return mode == "exit130" ? 130 : 0;
        std::signal(SIGINT, [](int) { std::_Exit(130); });
        std::ofstream(args[8] / "started") << "1";
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
        while (!fs::exists(args[8] / "finish")) {
            if (std::chrono::steady_clock::now() >= deadline)
                return 6;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        fs::remove(state);
    }

    std::ofstream(output, std::ios::binary)
        << "1\r\n00:00:00,123 --> 00:00:02,456\r\nSearchable caf\xc3\xa9\r\nsecond line\r\n\r\n"
           "2\n25:00:02,456 --> 25:00:03,000\nAnother cue\n\n";
    return 0;
}

int run(int argc, const fs::path* args) {
    const auto* offline = std::getenv("HF_HUB_OFFLINE");
    if (!offline || std::string_view(offline) != "1" || std::getenv("HF_TOKEN"))
        return 3;
    if (argc != 2 || args[1] != "--help")
        return make_transcript(argc, args);
    const auto mode = args[0].filename().string();
    if (mode.find("overflow") != mode.npos) {
        std::cerr << std::string(80 * 1024, 'x');
        return 0;
    }
    if (mode.find("preview") != mode.npos) {
        std::cout << "Preview local media without a model or transcript output.\n";
        return 0;
    }
    std::cout << "Production transcription with whisper.cpp CPU fallback.\n"
                 "  --device DEVICE       Preference order or 'list'.\n"
                 "  --format {srt,txt}    Output format.\n"
                 "  --model MODEL         Exact local GGML file.\n"
                 "  --offline             Never fetch.\n"
                 "  --output-dir OUTPUT_DIR\n";
    return 0;
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
        std::vector<fs::path> paths(argv, argv + argc);
        return run(argc, paths.data());
    } catch (const std::exception&) {
        return 7;
    }
}
