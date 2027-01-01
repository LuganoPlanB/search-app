// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <string>
#include <vector>

namespace planb::app {

extern std::atomic<bool> interrupted;
int run_cli(const std::vector<std::string>& arguments);

} // namespace planb::app
