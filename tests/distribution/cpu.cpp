// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <planb/llm.h>

#ifdef PLANB_TEST_WITH_HOST_ORT
#include <onnxruntime_c_api.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#endif

#include <array>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <memory>
#include <numeric>
#include <string>
#include <string_view>
#include <type_traits>

namespace {

namespace fs = std::filesystem;

#ifdef PLANB_TEST_WITH_HOST_ORT
using OrtEntry = decltype(&OrtGetApiBase);

#ifdef _WIN32
using Module = HMODULE;
Module load_host(const fs::path& path) {
    return LoadLibraryExW(path.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
}
Module find_mapped(const fs::path& path) {
    Module module = nullptr;
    return GetModuleHandleExW(0, path.c_str(), &module) ? module : nullptr;
}
void release_module(Module module) { FreeLibrary(module); }
OrtEntry entry(Module module) {
    return reinterpret_cast<OrtEntry>(GetProcAddress(module, "OrtGetApiBase"));
}
fs::path mapped_path(OrtEntry function) {
    Module owner = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(function), &owner))
        throw std::runtime_error("Can't identify mapped Windows ORT export owner");
    std::wstring path(32768, L'\0');
    const DWORD size = GetModuleFileNameW(owner, path.data(), static_cast<DWORD>(path.size()));
    if (!size || size >= path.size())
        throw std::runtime_error("Can't read mapped Windows ORT path");
    path.resize(size);
    return fs::path(path);
}
#else
using Module = void*;
Module load_host(const fs::path& path) { return dlopen(path.c_str(), RTLD_NOW | RTLD_GLOBAL); }
Module find_mapped(const fs::path& path) { return dlopen(path.c_str(), RTLD_NOLOAD | RTLD_NOW); }
void release_module(Module module) { dlclose(module); }
OrtEntry entry(Module module) { return reinterpret_cast<OrtEntry>(dlsym(module, "OrtGetApiBase")); }
fs::path mapped_path(OrtEntry function) {
    Dl_info info{};
    if (!dladdr(reinterpret_cast<const void*>(function), &info) || !info.dli_fname)
        throw std::runtime_error("Can't read mapped Linux ORT path");
    return fs::path(info.dli_fname);
}
#endif
using ModuleOwner = std::unique_ptr<std::remove_pointer_t<Module>, decltype(&release_module)>;

OrtEntry verify_mapped(Module module, const fs::path& expected, std::string_view version) {
    if (!module)
        throw std::runtime_error("Can't access mapped ORT library " + expected.string());
    const auto symbol = entry(module);
    if (!symbol)
        throw std::runtime_error("Missing mapped ORT export in " + expected.string());
    const auto mapped = mapped_path(symbol);
    if (!fs::equivalent(mapped, expected) || std::string_view(symbol()->GetVersionString()) != version)
        throw std::runtime_error("ORT mapped path or version mismatch for " + expected.string());
    std::cout << "Mapped ONNX Runtime " << version << " at " << mapped << '\n';
    return symbol;
}
#endif

void check(planb_llm_status status) {
    if (status != PLANB_LLM_OK)
        throw std::runtime_error(planb_llm_status_string(status));
}

void missing_model(const fs::path& runtime, const fs::path& model) {
    const auto runtime_path = fs::canonical(runtime).u8string();
    const auto model_path = fs::canonical(model).u8string();
    planb_llm_embedder* raw = nullptr;
    const auto status = planb_llm_embedder_open(PLANB_LLM_E5_INT8,
        reinterpret_cast<const char*>(runtime_path.c_str()),
        reinterpret_cast<const char*>(model_path.c_str()), nullptr, &raw);
    const bool refused = !raw && status == PLANB_LLM_MODEL_MISSING;
    planb_llm_embedder_destroy(raw);
    if (!refused)
        throw std::runtime_error(planb_llm_status_string(status));
}

void exercise(const fs::path& runtime, const fs::path& model) {
    const auto runtime_file = fs::canonical(runtime);
    const auto runtime_path = runtime_file.u8string();
    const auto model_path = fs::canonical(model).u8string();
    const planb_llm_session_options cpu{sizeof(cpu), PLANB_LLM_CPU, nullptr, 0, 0};
    planb_llm_embedder* raw = nullptr;
    check(planb_llm_embedder_open_with_options(PLANB_LLM_E5_INT8,
        reinterpret_cast<const char*>(runtime_path.c_str()),
        reinterpret_cast<const char*>(model_path.c_str()), &cpu, nullptr, &raw));
    const std::unique_ptr<planb_llm_embedder, decltype(&planb_llm_embedder_destroy)>
        embedder(raw, planb_llm_embedder_destroy);
    const std::string_view text = "station lockers";
    const planb_llm_text query{text.data(), text.size(), PLANB_LLM_QUERY};
    std::array<float, PLANB_LLM_EMBEDDING_DIMENSIONS> output{};
    check(planb_llm_embed(embedder.get(), &query, 1, nullptr, output.data(), output.size()));
    planb_llm_provider_info info{};
    check(planb_llm_embedder_info(embedder.get(), &info));
    planb_llm_selection selected{};
    check(planb_llm_embedder_selection(embedder.get(), &selected));
    const auto norm = std::inner_product(output.begin(), output.end(), output.begin(), 0.0);
    if (std::string_view(info.runtime_version) != "1.32.0" || selected.device != PLANB_LLM_DEVICE_CPU ||
        selected.placement != PLANB_LLM_PLACEMENT_CPU || !selected.run_succeeded ||
        !std::isfinite(norm) || std::abs(norm - 1.0) > 0.00001)
        throw std::runtime_error("SDK did not produce the expected CPU embedding");
#ifdef PLANB_TEST_WITH_HOST_ORT
    const ModuleOwner pinned(find_mapped(runtime_file), release_module);
    verify_mapped(pinned.get(), runtime_file, "1.32.0");
#endif
    std::cout << "SDK ONNX Runtime " << info.runtime_version << " CPU vector with " << output.size() << " values\n";
}

#ifdef PLANB_TEST_WITH_HOST_ORT
void coexist(const fs::path& runtime, const fs::path& model, const fs::path& host_runtime) {
    if (!runtime.is_absolute() || !host_runtime.is_absolute() || fs::equivalent(runtime, host_runtime))
        throw std::runtime_error("Provide two distinct absolute ORT library paths");
    const auto path = fs::canonical(host_runtime);
    const ModuleOwner host(load_host(path), release_module);
    const auto get_base = verify_mapped(host.get(), path, "1.21.0");
    const auto* base = get_base();
    const auto* api = base->GetApi(ORT_API_VERSION);
    if (!api)
        throw std::runtime_error("Host ONNX API is unavailable");
    OrtEnv* raw = nullptr;
    if (OrtStatus* error = api->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "host-ort-1.21", &raw)) {
        api->ReleaseStatus(error);
        throw std::runtime_error("Host ONNX environment creation failed");
    }
    const std::unique_ptr<OrtEnv, decltype(api->ReleaseEnv)> environment(raw, api->ReleaseEnv);
    exercise(runtime, model);
    if (base != get_base() || std::string_view(base->GetVersionString()) != "1.21.0")
        throw std::runtime_error("Host ONNX function table changed");
    char** providers = nullptr;
    int count = 0;
    if (OrtStatus* error = api->GetAvailableProviders(&providers, &count)) {
        api->ReleaseStatus(error);
        throw std::runtime_error("Host ONNX provider query failed");
    }
    if (OrtStatus* error = api->ReleaseAvailableProviders(providers, count)) {
        api->ReleaseStatus(error);
        throw std::runtime_error("Host ONNX provider cleanup failed");
    }
    if (count < 1)
        throw std::runtime_error("Host ONNX provider list is empty");
    std::cout << "Host ONNX Runtime " << base->GetVersionString() << " remained active\n";
}
#endif

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
        if (argc == 4 && fs::path(argv[1]) == "--missing-model") {
            missing_model(argv[2], argv[3]);
            return 0;
        }
        if (argc == 3) {
            exercise(argv[1], argv[2]);
            return 0;
        }
#ifdef PLANB_TEST_WITH_HOST_ORT
        if (argc == 4) {
            coexist(argv[1], argv[2], argv[3]);
            return 0;
        }
#endif
        return 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
