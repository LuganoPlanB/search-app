// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "cli.hpp"
#ifdef PLANB_BUILD_DESKTOP
#include "desktop/application.hpp"
#endif

#include <csignal>
#include <filesystem>
#include <iostream>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace planb::app {
static_assert(std::atomic<bool>::is_always_lock_free);
std::atomic<bool> interrupted{false};
}

namespace {

#ifdef _WIN32
BOOL WINAPI interrupt(DWORD event) {
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT)
        return FALSE;
    planb::app::interrupted.store(true, std::memory_order_relaxed);
    return TRUE;
}
#else
void interrupt(int) {
    planb::app::interrupted.store(true, std::memory_order_relaxed);
}
#endif

// Dispatch convention from local-ai-transcribe's native/main.cpp by Jaromil:
// native Unicode argv feeds a shared argument entry point.
int entry(const std::vector<std::string>& arguments) {
#ifdef PLANB_BUILD_DESKTOP
    if (arguments.empty()) {
#ifdef _WIN32
        DWORD owner = 0;
        if (GetConsoleProcessList(&owner, 1) == 1 && owner == GetCurrentProcessId())
            FreeConsole();
#endif
        return planb::app::desktop::run();
    }
#endif
#ifdef _WIN32
    SetConsoleCtrlHandler(interrupt, TRUE);
#else
    std::signal(SIGINT, interrupt);
    std::signal(SIGTERM, interrupt);
    std::signal(SIGPIPE, SIG_IGN);
#endif
    return planb::app::run_cli(arguments);
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    try {
        std::vector<std::string> arguments;
        arguments.reserve(argc - 1);
        for (int i = 1; i < argc; ++i) {
            const auto utf8 = std::filesystem::path(argv[i]).u8string();
            arguments.emplace_back(utf8.begin(), utf8.end());
        }
        return entry(arguments);
    } catch (const std::exception&) {
        std::cerr << "arguments: invalid Unicode or unavailable resources\n";
        std::cout << "{\"schema_version\":1,\"command\":null,\"status\":\"invalid_argument\"}\n";
        return 2;
    }
}
#else
int main(int argc, char** argv) {
    return entry({argv + 1, argv + argc});
}
#endif
