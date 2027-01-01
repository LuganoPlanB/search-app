// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ort_cpu.hpp"

#include <iostream>

namespace {

enum class Call { disable_before_create, create, disable_after_create, release_status, release_environment };
enum class Failure { none, disable_before_create, create, disable_after_create };

struct Trace {
    Failure failure;
    std::array<Call, 5> calls{};
    size_t count = 0;
    bool invalid = false;

    void record(Call call) noexcept {
        if (count < calls.size())
            calls[count++] = call;
        else
            invalid = true;
    }

    [[nodiscard]] bool matches(std::initializer_list<Call> expected) const noexcept {
        return !invalid && std::ranges::equal(std::span(calls).first(count), expected);
    }
};

Trace trace{Failure::none};
int environment_token;
int status_token;
const auto environment = reinterpret_cast<OrtEnv*>(&environment_token);
const auto failure_status = reinterpret_cast<OrtStatus*>(&status_token);

OrtStatus* ORT_API_CALL create_environment(OrtLoggingLevel, const char*, OrtEnv** result) noexcept {
    trace.record(Call::create);
    *result = trace.failure == Failure::create ? nullptr : environment;
    return *result ? nullptr : failure_status;
}

OrtStatus* ORT_API_CALL disable_telemetry(const OrtEnv* result) noexcept {
    if (!result) {
        trace.record(Call::disable_before_create);
        return trace.failure == Failure::disable_before_create ? failure_status : nullptr;
    }
    trace.record(Call::disable_after_create);
    trace.invalid |= result != environment;
    return trace.failure == Failure::disable_after_create ? failure_status : nullptr;
}

void ORT_API_CALL release_status(OrtStatus* status) noexcept {
    trace.record(Call::release_status);
    trace.invalid |= status != failure_status;
}

void ORT_API_CALL release_environment(OrtEnv* result) noexcept {
    trace.record(Call::release_environment);
    trace.invalid |= result != environment;
}

bool fails_closed(const OrtApi& api, Failure failure, std::initializer_list<Call> expected) {
    trace = Trace{failure};
    try {
        (void)planb::llm::detail::acquire_cpu_environment(api);
    } catch (const planb::llm::InferenceError& error) {
        return error.status() == PLANB_LLM_PROVIDER_UNAVAILABLE && trace.matches(expected);
    }
    return false;
}

} // namespace

int main() {
    OrtApi api{};
    api.CreateEnv = create_environment;
    api.DisableTelemetryEvents = disable_telemetry;
    api.ReleaseStatus = release_status;
    api.ReleaseEnv = release_environment;

    {
        const auto ready = planb::llm::detail::acquire_cpu_environment(api);
        const auto reused = planb::llm::detail::acquire_cpu_environment(api);
        if (ready.get() != environment || ready != reused ||
            !trace.matches({Call::disable_before_create, Call::create, Call::disable_after_create})) {
            std::cerr << "Telemetry suppression did not surround initial environment creation, or the environment was not reused.\n";
            return 1;
        }
    }
    if (!trace.matches({Call::disable_before_create, Call::create, Call::disable_after_create, Call::release_environment}) ||
        !fails_closed(api, Failure::disable_before_create, {Call::disable_before_create, Call::release_status}) ||
        !fails_closed(api, Failure::create, {Call::disable_before_create, Call::create, Call::release_status}) ||
        !fails_closed(api, Failure::disable_after_create,
            {Call::disable_before_create, Call::create, Call::disable_after_create, Call::release_status, Call::release_environment})) {
        std::cerr << "CPU environment failure escaped or did not release its resources.\n";
        return 1;
    }
}
