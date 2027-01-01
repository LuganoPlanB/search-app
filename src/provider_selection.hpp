// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <planb/llm.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <optional>
#include <thread>

namespace planb::llm::detail {

struct ProviderDevice {
    planb_llm_device kind;
    uint32_t vendor_id;
    uint32_t device_id;
    std::string name;
};

inline std::optional<planb_llm_device> forced_device(planb_llm_mode mode) noexcept {
    if (mode == PLANB_LLM_ONNX_FORCE_NPU)
        return PLANB_LLM_DEVICE_NPU;
    if (mode == PLANB_LLM_ONNX_FORCE_GPU)
        return PLANB_LLM_DEVICE_GPU;
    return std::nullopt;
}

struct ProviderSelection {
    planb_llm_selection info{};
    std::string provider = "CPUExecutionProvider";

    explicit ProviderSelection(planb_llm_mode mode)
        : info{mode, PLANB_LLM_DEVICE_CPU, 0, 0, PLANB_LLM_PLACEMENT_CPU,
            PLANB_LLM_PLACEMENT_UNKNOWN, PLANB_LLM_CPU_REQUESTED, 0, 0} {}
};

template<class Session>
struct ProviderSetup {
    ProviderSelection selection{PLANB_LLM_ONNX_HARDWARE};
    std::optional<Session> session;
};

/* Attempt returns a session only if its assignment is understood and
   admissible. A configured EP or a device enumeration alone proves neither. */
template<class Session, class Candidate, class Attempt>
void select_device(ProviderSetup<Session>& setup, std::span<const Candidate> candidates, Attempt attempt,
                   std::stop_token stop) {
    auto& selection = setup.selection;
    const auto forced = forced_device(selection.info.requested);
    for (const auto kind : {PLANB_LLM_DEVICE_NPU, PLANB_LLM_DEVICE_GPU}) {
        if (forced && kind != *forced)
            continue;
        for (const auto& candidate : candidates) {
            const auto& device = candidate.device;
            if (stop.stop_requested())
                return;
            if (device.kind != kind || (forced && device.name.ends_with(".AUTO")))
                continue;
            selection.info.phases |= PLANB_LLM_PHASE_GRAPH_SETUP;
            const auto [status, placement] = attempt(candidate, setup.session);
            selection.info.reason = status;
            selection.info.last_hardware_placement = placement;
            if (status == PLANB_LLM_SELECTED && setup.session && placement == PLANB_LLM_PLACEMENT_HARDWARE) {
                selection.info.device = device.kind;
                selection.info.vendor_id = device.vendor_id;
                selection.info.device_id = device.device_id;
                selection.info.placement = placement;
                selection.provider = device.name;
                return;
            }
            if (status == PLANB_LLM_SELECTED)
                selection.info.reason = PLANB_LLM_PLACEMENT_REJECTED;
            setup.session.reset();
        }
    }
}

/* The driver can be inside an uninterruptible synchronous ORT call. Keep the
   attempt and its runtime alive and admit only one hardware setup at a time. */
template<class Result, class Work>
std::optional<Result> bounded_provider_setup(std::atomic_flag& busy, std::chrono::milliseconds timeout,
    std::stop_token cancel, planb_llm_selection& selection, Work work) {
    struct Setup {
        std::mutex mutex;
        std::condition_variable_any changed;
        std::stop_source stop;
        std::optional<Result> result;
        std::exception_ptr error;
        std::atomic_uint32_t phases{0};
        bool done = false;
        bool abandoned = false;
    };
    auto setup = std::make_shared<Setup>();
    if (busy.test_and_set(std::memory_order_acquire)) {
        selection.reason = PLANB_LLM_SETUP_BUSY;
        return {};
    }
    try {
        std::thread([setup, &busy, work = std::move(work)]() mutable {
            try {
                setup->result.emplace(work(setup->stop.get_token(), setup->phases));
            } catch (...) {
                setup->error = std::current_exception();
            }
            {
                const std::lock_guard lock(setup->mutex);
                if (setup->abandoned)
                    setup->result.reset();
                busy.clear(std::memory_order_release);
                setup->done = true;
            }
            setup->changed.notify_all();
        }).detach();
    } catch (...) {
        busy.clear(std::memory_order_release);
        throw;
    }
    std::unique_lock lock(setup->mutex);
    if (!setup->changed.wait_for(lock, cancel, timeout, [&] { return setup->done; })) {
        setup->abandoned = true;
        setup->stop.request_stop();
        selection.phases |= setup->phases.load(std::memory_order_relaxed);
        selection.reason = PLANB_LLM_SETUP_TIMED_OUT;
        return {};
    }
    if (setup->error) {
        selection.phases |= setup->phases.load(std::memory_order_relaxed);
        std::rethrow_exception(setup->error);
    }
    return std::move(setup->result);
}

} // namespace planb::llm::detail
