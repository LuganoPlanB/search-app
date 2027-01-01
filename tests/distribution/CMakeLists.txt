# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.25)
project(PlanBExternalDistribution LANGUAGES CXX)
enable_testing()
set(PLANB_PACKAGE_VERSION "0.1.0" CACHE STRING "Expected SDK package version")
find_package(PlanBSearch ${PLANB_PACKAGE_VERSION} EXACT CONFIG REQUIRED)
add_executable(pack_config pack_config.cpp)
target_compile_features(pack_config PRIVATE cxx_std_20)
target_link_libraries(pack_config PRIVATE PlanB::Search)
if(WIN32)
    add_custom_command(TARGET pack_config POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        ${PlanBSearch_RUNTIME_DLLS} "$<TARGET_FILE_DIR:pack_config>" VERBATIM)
endif()
add_test(NAME distribution.missing-pack COMMAND pack_config missing "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME distribution.malformed-config COMMAND pack_config malformed "${CMAKE_CURRENT_BINARY_DIR}")

if(PLANB_TEST_RUNTIME AND PLANB_TEST_MODEL)
    find_package(PlanBLLM ${PLANB_PACKAGE_VERSION} EXACT CONFIG REQUIRED)
    add_executable(cpu_distribution cpu.cpp)
    target_compile_features(cpu_distribution PRIVATE cxx_std_20)
    target_link_libraries(cpu_distribution PRIVATE PlanB::LLM)
    add_test(NAME distribution.offline-cpu COMMAND cpu_distribution
        "${PLANB_TEST_RUNTIME}" "${PLANB_TEST_MODEL}")
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/empty-model-directory")
    add_test(NAME distribution.missing-model COMMAND cpu_distribution
        --missing-model "${PLANB_TEST_RUNTIME}" "${CMAKE_CURRENT_BINARY_DIR}/empty-model-directory")
    if((WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux") AND PLANB_TEST_HOST_ORT AND PLANB_TEST_HOST_ORT_INCLUDE)
        target_include_directories(cpu_distribution SYSTEM PRIVATE "${PLANB_TEST_HOST_ORT_INCLUDE}")
        target_compile_definitions(cpu_distribution PRIVATE PLANB_TEST_WITH_HOST_ORT)
        if(CMAKE_DL_LIBS)
            target_link_libraries(cpu_distribution PRIVATE "${CMAKE_DL_LIBS}")
        endif()
        add_test(NAME distribution.host-ort-coexistence COMMAND cpu_distribution
            "${PLANB_TEST_RUNTIME}" "${PLANB_TEST_MODEL}" "${PLANB_TEST_HOST_ORT}")
        set_tests_properties(distribution.host-ort-coexistence PROPERTIES TIMEOUT 60)
    endif()
    set_tests_properties(distribution.offline-cpu PROPERTIES TIMEOUT 60)
endif()
