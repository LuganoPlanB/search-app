#pragma once

#include <atomic>
#include <string>
#include <vector>

namespace planb::app {

extern std::atomic<bool> interrupted;
int run_cli(const std::vector<std::string>& arguments);

} // namespace planb::app
