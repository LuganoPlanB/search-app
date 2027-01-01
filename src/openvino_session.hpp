// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "ort_cpu.hpp"

namespace planb::llm::detail {

inline constexpr size_t openvino_tokens = 128;
inline constexpr char openvino_version[] = "2026.5.1";

class OpenVinoSession {
public:
    OpenVinoSession(const std::filesystem::path& runtime, const std::filesystem::path& model,
                    const ModelFile& model_pin, planb_llm_mode mode, bool embedding, std::stop_token stop);
    ~OpenVinoSession();
    [[nodiscard]] planb_llm_selection selection() const noexcept;
    [[nodiscard]] static const char* provider() noexcept { return "OpenVINO"; }
    // One independently validated output per fixed-shape request.
    [[nodiscard]] std::vector<float> run(const TokenBatch& batch, size_t row, std::stop_token stop) const;

private:
    struct Impl;
    std::unique_ptr<Impl> data_;
};

} // namespace planb::llm::detail
