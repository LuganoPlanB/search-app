# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.25)
project(PlanBRehearsalBenchmark LANGUAGES CXX)

set(PLANB_BENCH_SDK "" CACHE PATH "Unpacked installed SDK root")
if(NOT IS_DIRECTORY "${PLANB_BENCH_SDK}")
    message(FATAL_ERROR "Set PLANB_BENCH_SDK to an unpacked installed SDK")
endif()
find_package(PlanBLLM 0.1 CONFIG REQUIRED PATHS "${PLANB_BENCH_SDK}" NO_DEFAULT_PATH)

add_executable(planb_sdk_bench main.cpp)
target_compile_features(planb_sdk_bench PRIVATE cxx_std_20)
set_target_properties(planb_sdk_bench PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(planb_sdk_bench PRIVATE PlanB::LLM)
if(MSVC)
    target_compile_options(planb_sdk_bench PRIVATE /utf-8 /W4)
else()
    target_compile_options(planb_sdk_bench PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(MINGW)
    target_link_options(planb_sdk_bench PRIVATE -municode)
endif()
