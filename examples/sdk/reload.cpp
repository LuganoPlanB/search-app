// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <planb/search.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <filesystem>
#include <iostream>
#include <memory>

namespace {

namespace fs = std::filesystem;

#ifdef _WIN32
using Module = HMODULE;
Module load(const fs::path& path) {
    return LoadLibraryExW(path.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
}
auto symbol(Module module, const char* name) { return GetProcAddress(module, name); }
bool unload(Module module) { return FreeLibrary(module) != 0; }
bool still_loaded(const fs::path& path) { return GetModuleHandleW(path.c_str()) != nullptr; }
#else
using Module = void*;
Module load(const fs::path& path) { return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL); }
auto symbol(Module module, const char* name) { return dlsym(module, name); }
bool unload(Module module) { return dlclose(module) == 0; }
bool still_loaded(const fs::path& path) {
    Module module = dlopen(path.c_str(), RTLD_NOLOAD | RTLD_NOW);
    if (!module)
        return false;
    unload(module);
    return true;
}
#endif

void exercise(Module module) {
    const auto version = reinterpret_cast<decltype(&planb_search_get_abi_version)>(
        symbol(module, "planb_search_get_abi_version"));
    const auto open = reinterpret_cast<decltype(&planb_search_engine_open)>(
        symbol(module, "planb_search_engine_open"));
    const auto release = reinterpret_cast<decltype(&planb_search_engine_release)>(
        symbol(module, "planb_search_engine_release"));
    if (!version || !open || !release || version() != PLANB_SEARCH_ABI_VERSION)
        throw std::runtime_error("SDK export or ABI mismatch");

    const planb_search_engine_options options{
        sizeof(options), PLANB_SEARCH_ABI_VERSION, PLANB_SEARCH_CAP_FOLDER, 0};
    planb_search_engine* raw = nullptr;
    const auto status = open(&options, &raw);
    const std::unique_ptr<planb_search_engine, decltype(release)> engine(raw, release);
    if (status.code != PLANB_SEARCH_OK || !engine)
        throw std::runtime_error("SDK startup failed");
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
        if (argc != 2)
            return 2;
        const auto library = fs::canonical(argv[1]);
        for (unsigned attempt = 0; attempt < 3; ++attempt) {
            const auto module = load(library);
            if (!module)
                throw std::runtime_error("Could not load SDK by its absolute path");
            try {
                exercise(module);
            } catch (...) {
                unload(module);
                throw;
            }
            if (!unload(module) || still_loaded(library))
                throw std::runtime_error("SDK module is still loaded after cleanup");
        }
        std::cout << "Three load/use/unload cycles verified\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
