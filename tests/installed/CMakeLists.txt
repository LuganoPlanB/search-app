# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.25)
project(PlanBInstalledClients LANGUAGES C CXX)

enable_testing()
find_package(PlanBLLM ${PLANB_PACKAGE_VERSION} EXACT CONFIG REQUIRED PATHS "${PLANB_TEST_PREFIX}" NO_DEFAULT_PATH)
add_executable(installed_llm ../models.cpp)
set_target_properties(installed_llm PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(installed_llm PRIVATE PlanB::LLM)
add_test(NAME llm.installed-resolver COMMAND installed_llm resolution)
add_test(NAME llm.installed-import COMMAND installed_llm import)
add_executable(installed_llm_c ../llm_c_api.c)
target_compile_features(installed_llm_c PRIVATE c_std_11)
set_target_properties(installed_llm_c PROPERTIES C_EXTENSIONS OFF)
target_link_libraries(installed_llm_c PRIVATE PlanB::LLM)
add_test(NAME llm.installed-c COMMAND installed_llm_c)
if(PLANB_TEST_LLM_MODEL)
    add_test(NAME llm.installed-c-embeddings COMMAND installed_llm_c
        "${PLANB_TEST_LLM_RUNTIME}" "${PLANB_TEST_LLM_MODEL}")
    set_tests_properties(llm.installed-c-embeddings PROPERTIES TIMEOUT 65)
endif()
if(PLANB_TEST_LLM_MMARCO_MODEL)
    add_test(NAME llm.installed-c-rerank COMMAND installed_llm_c rerank
        "${PLANB_TEST_LLM_RUNTIME}" "${PLANB_TEST_LLM_MMARCO_MODEL}")
    set_tests_properties(llm.installed-c-rerank PROPERTIES TIMEOUT 65)
endif()

option(PLANB_TEST_SEARCH "Check installed search SDK clients" ON)
if(NOT PLANB_TEST_SEARCH)
    return()
endif()
find_package(PlanBSearch ${PLANB_PACKAGE_VERSION} EXACT CONFIG REQUIRED PATHS "${PLANB_TEST_PREFIX}" NO_DEFAULT_PATH)

add_executable(installed_c engine.c)
target_compile_features(installed_c PRIVATE c_std_11)
set_target_properties(installed_c PROPERTIES C_EXTENSIONS OFF)
target_link_libraries(installed_c PRIVATE PlanB::Search)
add_test(NAME sdk.installed-c COMMAND installed_c)

add_executable(installed_cpp engine.cpp)
target_compile_features(installed_cpp PRIVATE cxx_std_20)
set_target_properties(installed_cpp PROPERTIES CXX_EXTENSIONS OFF)
target_compile_definitions(installed_cpp PRIVATE PLANB_TEST_EXPECT_REGEX=$<BOOL:${PLANB_TEST_EXPECT_REGEX}>)
target_link_libraries(installed_cpp PRIVATE PlanB::Search)
add_test(NAME sdk.installed-cpp COMMAND installed_cpp)

# Manual production acceptance. The regular installed test suite uses no speech weights.
add_executable(installed_media_production EXCLUDE_FROM_ALL ../../examples/sdk/media.cpp)
target_compile_features(installed_media_production PRIVATE cxx_std_20)
target_link_libraries(installed_media_production PRIVATE PlanB::Search)
set_target_properties(installed_media_production PROPERTIES CXX_EXTENSIONS OFF)

add_executable(installed_commands ../query_commands.cpp)
set_target_properties(installed_commands PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(installed_commands PRIVATE PlanB::Search PlanB::LLM)
if(MSVC)
    target_compile_options(installed_commands PRIVATE /utf-8)
endif()
add_test(NAME sdk.installed-command-fallback COMMAND installed_commands)
if(PLANB_TEST_LLM_BOTPSY_MODEL)
    add_test(NAME sdk.installed-command-botpsy COMMAND installed_commands "${PLANB_TEST_LLM_BOTPSY_MODEL}")
    set_tests_properties(sdk.installed-command-botpsy PROPERTIES TIMEOUT 270)
endif()

if(PLANB_TEST_LLM_MODEL AND PLANB_TEST_LLM_MMARCO_MODEL)
    add_executable(installed_retrieval ../search_retrieval_eval.cpp)
    set_target_properties(installed_retrieval PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(installed_retrieval PRIVATE PlanB::Search PlanB::LLM)
    if(WIN32)
        target_link_libraries(installed_retrieval PRIVATE psapi)
    endif()
    if(PLANB_TEST_JOINT_QUALIFIED)
        set(joint_modes installed-v2 installed-v3)
    else()
        set(joint_modes release-unqualified)
    endif()
    foreach(mode IN LISTS joint_modes)
        set(test_name sdk.installed-${mode})
        set(inputs "${PLANB_TEST_LLM_RUNTIME}" "${PLANB_TEST_LLM_MODEL}" "${PLANB_TEST_LLM_MMARCO_MODEL}"
            "${CMAKE_CURRENT_SOURCE_DIR}/../fixtures" "${mode}")
        if(WIN32 AND PLANB_TEST_RECOLL_BUNDLE)
            add_test(NAME ${test_name} COMMAND ${CMAKE_COMMAND}
                "-Dtest_exe=$<TARGET_FILE:installed_retrieval>" "-Dtest_inputs=${inputs}"
                "-Dbundle_zip=${PLANB_TEST_RECOLL_BUNDLE}"
                "-Dtest_dir=${CMAKE_CURRENT_BINARY_DIR}/recoll-${mode}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/../retrieval_evaluation.cmake")
        else()
            add_test(NAME ${test_name} COMMAND installed_retrieval ${inputs})
        endif()
        set_tests_properties(${test_name} PROPERTIES TIMEOUT 150)
        if(PLANB_TEST_LLM_FP32_MODEL)
            set_tests_properties(${test_name} PROPERTIES
                ENVIRONMENT "PLANB_TEST_JOINT_FP32_MODEL=${PLANB_TEST_LLM_FP32_MODEL}")
        endif()
        if(WIN32)
            set_tests_properties(${test_name} PROPERTIES ENVIRONMENT_MODIFICATION
                "PATH=path_list_prepend:${PLANB_TEST_BIN_DIR}")
        endif()
    endforeach()
endif()

if(WIN32)
    set_tests_properties(sdk.installed-c sdk.installed-cpp sdk.installed-command-fallback PROPERTIES
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${PLANB_TEST_BIN_DIR}")
    if(PLANB_TEST_LLM_BOTPSY_MODEL)
        set_tests_properties(sdk.installed-command-botpsy PROPERTIES
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${PLANB_TEST_BIN_DIR}")
    endif()
endif()
