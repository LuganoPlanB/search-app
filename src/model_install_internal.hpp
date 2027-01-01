// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "models_internal.hpp"

#include <chrono>
#include <span>

namespace planb::llm::detail {

using ModelSink = std::function<void(std::span<const char>)>;
using TransferDeadline = std::chrono::steady_clock::time_point;
using ModelTransfer = std::function<void(const ModelManifest&, const ModelFile&, std::string_view,
                                         const ModelSink&, std::stop_token, TransferDeadline)>;

[[nodiscard]] ResolvedModel acquire_with_transport(const ModelManifest& manifest,
                                                   const ModelStorage& storage,
                                                   const ModelAcquisitionOptions& options,
                                                   const ModelTransfer& transfer);

#ifdef _WIN32
void transfer_winhttp(const ModelManifest& manifest, const ModelFile& file, std::string_view token,
                      const ModelSink& sink, std::stop_token stop, TransferDeadline deadline,
                      std::optional<std::uint16_t> loopback_port = {});
#endif

} // namespace planb::llm::detail
