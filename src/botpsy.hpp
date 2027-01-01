// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <chrono>
#include <filesystem>
#include <stop_token>
#include <string>
#include <string_view>

namespace planb::llm::detail {

inline constexpr size_t botpsy_context_tokens = 1536;
inline constexpr std::string_view botpsy_clarify = "{\"clarify\":true}";

class BotPsy {
public:
    BotPsy(const std::filesystem::path& path, std::stop_token stop);
    ~BotPsy();
    BotPsy(const BotPsy&) = delete;
    BotPsy& operator=(const BotPsy&) = delete;

    // Returns a complete constrained response, or empty on timeout.
    std::string propose(std::string_view prompt, std::string_view expected,
                        std::chrono::steady_clock::time_point deadline, std::stop_token stop) const;

private:
    struct State;
    State* state_;
};

} // namespace planb::llm::detail
