// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "provider_selection.hpp"

#include <future>
#include <iostream>

namespace {

using namespace planb::llm;
using namespace planb::llm::detail;
using namespace std::chrono_literals;

struct FakeDevice {
    ProviderDevice device;
    planb_llm_selection_reason status;
    planb_llm_placement placement;
};

int injected() {
    const FakeDevice intel{{PLANB_LLM_DEVICE_NPU, 0x8086, 1, "IntelNPU"},
        PLANB_LLM_SELECTED, PLANB_LLM_PLACEMENT_HARDWARE};
    const FakeDevice qualcomm{{PLANB_LLM_DEVICE_NPU, 0x5143, 2, "QualcommNPU"},
        PLANB_LLM_SELECTED, PLANB_LLM_PLACEMENT_HARDWARE};
    const FakeDevice amd{{PLANB_LLM_DEVICE_NPU, 0x1022, 3, "AMDNPU"},
        PLANB_LLM_SELECTED, PLANB_LLM_PLACEMENT_HARDWARE};
    const FakeDevice gpu{{PLANB_LLM_DEVICE_GPU, 0x1002, 4, "GPU"},
        PLANB_LLM_SELECTED, PLANB_LLM_PLACEMENT_HARDWARE};
    const auto attempt = [](const FakeDevice& candidate, std::optional<int>& session) {
        if (candidate.status == PLANB_LLM_SELECTED)
            session = static_cast<int>(candidate.device.device_id);
        return std::pair{candidate.status, candidate.placement};
    };
    for (const auto& device : {intel, qualcomm, amd}) {
        ProviderSetup<int> setup;
        const std::array candidates{gpu, device};
        select_device(setup, std::span<const FakeDevice>(candidates), attempt, {});
        const auto& info = setup.selection.info;
        if (!setup.session || *setup.session != device.device.device_id || info.device != PLANB_LLM_DEVICE_NPU ||
            info.vendor_id != device.device.vendor_id || info.placement != PLANB_LLM_PLACEMENT_HARDWARE ||
            setup.selection.provider != device.device.name || info.run_succeeded)
            return 1;
    }

    auto mixed = intel;
    mixed.placement = PLANB_LLM_PLACEMENT_MIXED;
    ProviderSetup<int> rejected;
    select_device(rejected, std::span<const FakeDevice>(&mixed, 1), attempt, {});
    if (rejected.session || rejected.selection.info.device != PLANB_LLM_DEVICE_CPU ||
        rejected.selection.info.reason != PLANB_LLM_PLACEMENT_REJECTED ||
        rejected.selection.info.last_hardware_placement != PLANB_LLM_PLACEMENT_MIXED)
        return 2;

    auto failed = qualcomm;
    failed.status = PLANB_LLM_GRAPH_REJECTED;
    failed.placement = PLANB_LLM_PLACEMENT_UNKNOWN;
    for (const auto count : {1u, 3u}) {
        const std::array candidates{gpu, mixed, failed};
        ProviderSetup<int> fallback;
        select_device(fallback, std::span<const FakeDevice>(candidates).first(count), attempt, {});
        if (!fallback.session || fallback.selection.info.device != PLANB_LLM_DEVICE_GPU ||
            fallback.selection.info.device_id != gpu.device.device_id ||
            fallback.selection.info.phases != PLANB_LLM_PHASE_GRAPH_SETUP)
            return 3;
    }
    auto automatic_gpu = gpu;
    automatic_gpu.device = {PLANB_LLM_DEVICE_GPU, 0x8086, 5, "OpenVINOExecutionProvider.AUTO"};
    const std::array dual_device_plugin{intel, automatic_gpu, gpu};
    ProviderSetup<int> forced_gpu;
    forced_gpu.selection.info.requested = PLANB_LLM_ONNX_FORCE_GPU;
    select_device(forced_gpu, std::span<const FakeDevice>(dual_device_plugin), attempt, {});
    if (!forced_gpu.session || forced_gpu.selection.info.device != PLANB_LLM_DEVICE_GPU ||
        forced_gpu.selection.info.device_id != gpu.device.device_id)
        return 11;

    ProviderSetup<int> forced_npu;
    forced_npu.selection.info.requested = PLANB_LLM_ONNX_FORCE_NPU;
    auto automatic_npu = automatic_gpu;
    automatic_npu.device.kind = PLANB_LLM_DEVICE_NPU;
    const std::array no_explicit_npu{gpu, automatic_npu, failed};
    select_device(forced_npu, std::span<const FakeDevice>(no_explicit_npu), attempt, {});
    if (forced_npu.session || forced_npu.selection.info.reason != PLANB_LLM_GRAPH_REJECTED)
        return 12;
    return 0;
}

int timeout() {
    static std::atomic_flag busy;
    auto releaser = std::make_shared<std::promise<void>>();
    auto release = releaser->get_future();
    auto cleaner = std::make_shared<std::promise<void>>();
    auto cleaned = cleaner->get_future();
    std::shared_ptr<void> on_exit(nullptr, [cleaner](void*) { cleaner->set_value(); });
    planb_llm_selection report{};
    const auto overdue = bounded_provider_setup<int>(busy, 500ms, {}, report,
        [release = std::move(release), on_exit = std::move(on_exit)](std::stop_token stop, auto& phases) {
            phases.store(PLANB_LLM_PHASE_GRAPH_SETUP, std::memory_order_relaxed);
            return release.wait_for(4s) == std::future_status::ready && stop.stop_requested();
        });
    planb_llm_selection busy_report{};
    const auto second = bounded_provider_setup<int>(busy, 10ms, {}, busy_report,
        [](std::stop_token, auto&) { return 2; });
    releaser->set_value();
    if (cleaned.wait_for(2s) != std::future_status::ready)
        return 4;
    if (overdue || second || report.reason != PLANB_LLM_SETUP_TIMED_OUT ||
        report.phases != PLANB_LLM_PHASE_GRAPH_SETUP ||
        busy_report.reason != PLANB_LLM_SETUP_BUSY)
        return 5;

    const auto settled = bounded_provider_setup<int>(busy, 2s, {}, report,
        [](std::stop_token, auto&) { return 3; });
    return settled == 3 ? 0 : 6;
}

bool expected_cpu(const planb_llm_selection& selection, planb_llm_mode mode, bool used) {
    return selection.requested == mode && selection.device == PLANB_LLM_DEVICE_CPU &&
        selection.placement == PLANB_LLM_PLACEMENT_CPU &&
        selection.last_hardware_placement == PLANB_LLM_PLACEMENT_UNKNOWN &&
        selection.run_succeeded == used && (selection.phases & PLANB_LLM_PHASE_READY) != 0 &&
        (selection.phases & (PLANB_LLM_PHASE_REGISTRATION | PLANB_LLM_PHASE_GRAPH_SETUP)) == 0;
}

int startup(const std::filesystem::path& runtime, const std::filesystem::path& model, bool hardware) {
    // The impossible absolute path also exercises skipping an absent EP on
    // Windows. In CPU mode no discovery is attempted.
    const auto absent = (model / "not-installed" / "provider.dll").u8string();
    const planb_llm_installed_provider provider{reinterpret_cast<const char*>(absent.c_str()), 1,
        "0000000000000000000000000000000000000000000000000000000000000000"};
    const auto mode = hardware ? PLANB_LLM_ONNX_HARDWARE : PLANB_LLM_CPU;
    const planb_llm_session_options options{sizeof(options), mode, &provider, 1, 0};
    const Embedder embedder(PLANB_LLM_E5_INT8, runtime, model, {}, &options);
    const auto opened = embedder.selection();
    if (!expected_cpu(opened, mode, false) || std::string_view(embedder.info().provider) != "CPUExecutionProvider")
        return 7;
#ifdef _WIN32
    const auto missing = PLANB_LLM_NO_INSTALLED_PROVIDER;
#else
    const auto missing = PLANB_LLM_UNSUPPORTED_PLATFORM;
#endif
    if (opened.reason != (hardware ? missing : PLANB_LLM_CPU_REQUESTED) ||
        (!hardware && opened.phases != PLANB_LLM_PHASE_READY))
        return 8;
    constexpr std::array input{EmbeddingInput{"station lockers", PLANB_LLM_QUERY}};
    if (embedder.embed(input).size() != 1 || !expected_cpu(embedder.selection(), mode, true))
        return 9;
    std::cout << "requested=" << opened.requested << " provider=" << embedder.info().provider
              << " placement=" << opened.placement << " reason=" << opened.reason
              << " phases=" << opened.phases << " run_succeeded=1\n";
    return 0;
}

int forced_missing(const std::filesystem::path& runtime, const std::filesystem::path& model) {
    if (std::string_view(planb_llm_status_string(PLANB_LLM_PROVIDER_UNAVAILABLE)) !=
        "No compatible inference provider could be opened for the requested device and model.")
        return 14;
    const auto runtime_path = runtime.u8string();
    const auto model_path = model.u8string();
    for (const auto mode : {PLANB_LLM_ONNX_FORCE_NPU, PLANB_LLM_ONNX_FORCE_GPU}) {
        const planb_llm_session_options options{sizeof(options), mode, nullptr, 0, 0};
        planb_llm_embedder* embedder = nullptr;
        const auto status = planb_llm_embedder_open_with_options(PLANB_LLM_E5_INT8,
            reinterpret_cast<const char*>(runtime_path.c_str()), reinterpret_cast<const char*>(model_path.c_str()),
            &options, nullptr, &embedder);
        const bool refused = !embedder && status == PLANB_LLM_PROVIDER_UNAVAILABLE;
        planb_llm_embedder_destroy(embedder);
        if (!refused)
            return 13;
    }
    return 0;
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
        if (argc == 2) {
            const std::filesystem::path mode(argv[1]);
            if (mode == "injected")
                return injected();
            if (mode == "timeout")
                return timeout();
        }
        if (argc == 4) {
            const std::filesystem::path mode(argv[1]);
            if (mode == "cpu" || mode == "missing")
                return startup(argv[2], argv[3], mode == "missing");
            if (mode == "forced-missing")
                return forced_missing(argv[2], argv[3]);
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
    }
    return 10;
}
