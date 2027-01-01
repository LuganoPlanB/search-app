// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <planb/llm.h>

namespace planb::app {

inline bool experimental_device(planb_llm_mode mode) noexcept {
    return mode == PLANB_LLM_OPENVINO_NPU || mode == PLANB_LLM_OPENVINO_GPU;
}

inline const char* semantic_store(planb_llm_mode mode) noexcept {
    switch (mode) {
    case PLANB_LLM_OPENVINO_NPU: return "semantic-e5-fp16-128-npu";
    case PLANB_LLM_OPENVINO_GPU: return "semantic-e5-fp16-128-gpu";
    default: return "semantic";
    }
}

inline const char* inference_device(planb_llm_device device) noexcept {
    switch (device) {
    case PLANB_LLM_DEVICE_NPU: return "npu";
    case PLANB_LLM_DEVICE_GPU: return "gpu";
    default: return "cpu";
    }
}

} // namespace planb::app
