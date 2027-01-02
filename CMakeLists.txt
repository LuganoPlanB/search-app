# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.25)
include(cmake/version.cmake)
project(PlanBSearchApp VERSION ${PLANB_VERSION} DESCRIPTION "PlanB Search" LANGUAGES C CXX)

include(GNUInstallDirs)
include(CTest)
# Promote only after the same candidate passes both frozen corpora with the
# qualified Windows Recoll runtime.
set(PLANB_SEARCH_JOINT_QUALIFIED ON)
if(WIN32)
    set(PLANB_RECOLL_BUNDLE_ZIP "" CACHE FILEPATH "Pinned Plan A ZIP for native Recoll tests")
endif()
include(cmake/ffssw.cmake)
include(cmake/ai-sdk.cmake)
find_package(Threads REQUIRED)

set(search_sources src/search.cpp src/content.cpp src/recoll_response.cpp
    src/sync_state.cpp src/hybrid.cpp src/hybrid_merge.cpp src/hybrid_progress.cpp src/hybrid_sources.cpp
    src/semantic.cpp src/semantic_storage.cpp src/predicates.cpp
    src/media.cpp src/media_job.cpp src/media_process.cpp src/media_srt.cpp src/media_index.cpp)
set(search_dependencies ffssw Threads::Threads)
set(search_definitions "PLANB_FFSSW_VERSION=\"${PLANB_FFSSW_VERSION}\"")
if(WIN32)
    list(APPEND search_sources src/recoll_windows.cpp src/sync_windows.cpp)
    list(APPEND search_dependencies bcrypt advapi32)
endif()
if(FFSSW_ENABLE_REGEX)
    list(APPEND search_definitions PLANB_SEARCH_ENABLE_REGEX)
endif()
add_library(planb-search STATIC ${search_sources})
add_library(PlanB::Search ALIAS planb-search)
target_compile_features(planb-search PRIVATE cxx_std_20)
target_compile_definitions(planb-search PRIVATE ${search_definitions})
if(PLANB_SEARCH_JOINT_QUALIFIED)
    target_compile_definitions(planb-search PRIVATE PLANB_SEARCH_ENABLE_QUALIFIED_JOINT)
endif()
target_include_directories(planb-search
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE "${planb_ai_private_headers}")
target_link_libraries(planb-search PUBLIC PlanB::AI PRIVATE ${search_dependencies})
set_target_properties(planb-search PROPERTIES CXX_EXTENSIONS OFF)
configure_file(cmake/backend-provenance.txt.in backend-provenance.txt @ONLY)

option(PLANB_TEST_STATIC_MEDIA "Build the model-free media fixtures for the musl smoke test" OFF)
if((BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING) OR PLANB_TEST_STATIC_MEDIA)
    add_executable(search_media_cli_fixture tests/search_media_cli.cpp)
    target_compile_features(search_media_cli_fixture PRIVATE cxx_std_20)
    target_link_libraries(search_media_cli_fixture PRIVATE Threads::Threads)
    add_executable(search_media_integration_tests tests/search_media_integration.cpp)
    target_include_directories(search_media_integration_tests PRIVATE src)
    target_link_libraries(search_media_integration_tests PRIVATE PlanB::Search PlanB::AI Threads::Threads)
endif()

if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
    find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
    add_test(NAME sdk.rehearsal-kit COMMAND "${Python3_EXECUTABLE}" -I
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/rehearsal_kit.py" -v)
    set_tests_properties(sdk.rehearsal-kit PROPERTIES TIMEOUT 30)

    foreach(model IN ITEMS BOTPSY E5_INT8 E5_FP32 MMARCO)
        set(PLANB_LLM_${model}_TEST_MODEL "" CACHE PATH "Optional ${model} search test model")
    endforeach()

    add_executable(search_media_tests tests/search_media.cpp)
    target_include_directories(search_media_tests PRIVATE src)
    target_link_libraries(search_media_tests PRIVATE PlanB::Search ${search_dependencies})
    foreach(mode IN ITEMS integration failures)
        add_test(NAME sdk.media-${mode} COMMAND ${CMAKE_COMMAND}
            "-Ddriver=$<TARGET_FILE:search_media_integration_tests>"
            "-Dfixture=$<TARGET_FILE:search_media_cli_fixture>" "-Dmode=${mode}"
            "-Dscratch=${CMAKE_CURRENT_BINARY_DIR}/media-${mode}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/search_media_integration.cmake")
        set_tests_properties(sdk.media-${mode} PROPERTIES TIMEOUT 25)
    endforeach()
    add_test(NAME sdk.media-probe COMMAND ${CMAKE_COMMAND}
        "-Ddriver=$<TARGET_FILE:search_media_tests>"
        "-Dfixture=$<TARGET_FILE:search_media_cli_fixture>"
        "-Dscratch=${CMAKE_CURRENT_BINARY_DIR}/media-probe"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/search_media_probe.cmake")
    add_test(NAME sdk.media-job COMMAND search_media_tests job
        "${CMAKE_CURRENT_BINARY_DIR}/media-job")
    set_tests_properties(sdk.media-job sdk.media-probe PROPERTIES TIMEOUT 20)
    if(WIN32)
        set_tests_properties(sdk.media-job sdk.media-probe sdk.media-integration sdk.media-failures
            PROPERTIES ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:ffssw>")
    endif()

    add_executable(search_cursor_tests tests/search_cursor.cpp)
    target_compile_features(search_cursor_tests PRIVATE cxx_std_20)
    target_compile_definitions(search_cursor_tests PRIVATE
        PLANB_TEST_EXPECT_REGEX=$<BOOL:${FFSSW_ENABLE_REGEX}>)
    target_link_libraries(search_cursor_tests PRIVATE PlanB::Search ffssw Threads::Threads)
    set_target_properties(search_cursor_tests PROPERTIES CXX_EXTENSIONS OFF)
    foreach(mode IN ITEMS differential concurrency replacement)
        add_test(NAME sdk.cursor-${mode} COMMAND search_cursor_tests ${mode})
        set_tests_properties(sdk.cursor-${mode} PROPERTIES TIMEOUT 45)
        if(WIN32)
            set_tests_properties(sdk.cursor-${mode} PROPERTIES ENVIRONMENT_MODIFICATION
                "PATH=path_list_prepend:$<TARGET_FILE_DIR:ffssw>")
        endif()
    endforeach()

    add_executable(search_hybrid_merge_tests tests/search_hybrid_merge.cpp src/hybrid_merge.cpp)
    target_include_directories(search_hybrid_merge_tests PRIVATE src include)
    target_link_libraries(search_hybrid_merge_tests PRIVATE PlanB::AI)
    target_compile_features(search_hybrid_merge_tests PRIVATE cxx_std_20)
    set_target_properties(search_hybrid_merge_tests PROPERTIES CXX_EXTENSIONS OFF)
    add_test(NAME sdk.hybrid-merge COMMAND search_hybrid_merge_tests)

    add_executable(search_hybrid_tests tests/search_hybrid.cpp src/hybrid_merge.cpp src/hybrid_progress.cpp)
    target_include_directories(search_hybrid_tests PRIVATE src)
    target_compile_features(search_hybrid_tests PRIVATE cxx_std_20)
    target_link_libraries(search_hybrid_tests PRIVATE PlanB::Search ffssw Threads::Threads)
    set_target_properties(search_hybrid_tests PROPERTIES CXX_EXTENSIONS OFF)
    foreach(mode IN ITEMS progressive ai-progressive queued-access cancellation names latency)
        add_test(NAME sdk.hybrid-${mode} COMMAND search_hybrid_tests ${mode})
        set_tests_properties(sdk.hybrid-${mode} PROPERTIES TIMEOUT 25)
        if(WIN32)
            set_tests_properties(sdk.hybrid-${mode} PROPERTIES ENVIRONMENT_MODIFICATION
                "PATH=path_list_prepend:$<TARGET_FILE_DIR:ffssw>")
        endif()
    endforeach()

    add_executable(search_content_tests tests/search_content.cpp src/recoll_response.cpp src/sync_state.cpp)
    target_include_directories(search_content_tests PRIVATE src)
    target_compile_features(search_content_tests PRIVATE cxx_std_20)
    target_link_libraries(search_content_tests PRIVATE PlanB::Search)
    add_test(NAME sdk.content-contract COMMAND search_content_tests)
    add_test(NAME sdk.content-protocol COMMAND search_content_tests protocol)
    add_test(NAME sdk.content-sync-state COMMAND search_content_tests sync-state)
    add_executable(search_predicate_tests tests/search_predicates.cpp)
    target_compile_features(search_predicate_tests PRIVATE cxx_std_20)
    target_link_libraries(search_predicate_tests PRIVATE PlanB::Search)
    set_target_properties(search_predicate_tests PROPERTIES CXX_EXTENSIONS OFF)
    add_test(NAME sdk.predicates COMMAND search_predicate_tests)
    set_tests_properties(sdk.predicates PROPERTIES TIMEOUT 25)
    if(WIN32)
        set_tests_properties(sdk.predicates PROPERTIES ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:ffssw>")
    endif()
    add_executable(query_command_tests tests/query_commands.cpp)
    target_link_libraries(query_command_tests PRIVATE PlanB::AI PlanB::Search)
    set_target_properties(query_command_tests PROPERTIES CXX_EXTENSIONS OFF)
    if(MSVC)
        target_compile_options(query_command_tests PRIVATE /utf-8)
    endif()
    add_test(NAME sdk.command-fallback COMMAND query_command_tests)
    set_tests_properties(sdk.command-fallback PROPERTIES TIMEOUT 20)
    if(PLANB_LLM_BOTPSY_TEST_MODEL)
        add_test(NAME sdk.command-botpsy COMMAND query_command_tests "${PLANB_LLM_BOTPSY_TEST_MODEL}")
        set_tests_properties(sdk.command-botpsy PROPERTIES TIMEOUT 270)
    endif()
    if(WIN32)
        set_tests_properties(sdk.command-fallback PROPERTIES
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:ffssw>")
        if(PLANB_LLM_BOTPSY_TEST_MODEL)
            set_tests_properties(sdk.command-botpsy PROPERTIES
                ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:ffssw>")
        endif()
    endif()
    if(PLANB_LLM_E5_INT8_TEST_MODEL)
        add_executable(search_semantic_tests tests/search_semantic.cpp)
        target_link_libraries(search_semantic_tests PRIVATE PlanB::Search PlanB::AI Threads::Threads)
        if(WIN32)
            target_link_libraries(search_semantic_tests PRIVATE advapi32)
        endif()
        set_target_properties(search_semantic_tests PROPERTIES CXX_EXTENSIONS OFF)
        if(MSVC)
            target_compile_options(search_semantic_tests PRIVATE /utf-8)
        endif()
        foreach(case IN ITEMS transactions offsets)
            add_test(NAME sdk.semantic-${case} COMMAND search_semantic_tests "${case}"
                "${ort_runtime}" "${PLANB_LLM_E5_INT8_TEST_MODEL}" "${PLANB_LLM_E5_FP32_TEST_MODEL}")
            set_tests_properties(sdk.semantic-${case} PROPERTIES TIMEOUT 120)
            if(WIN32)
                set_tests_properties(sdk.semantic-${case} PROPERTIES ENVIRONMENT_MODIFICATION
                    "PATH=path_list_prepend:$<TARGET_FILE_DIR:ffssw>")
            endif()
        endforeach()
    endif()
    if(PLANB_LLM_E5_INT8_TEST_MODEL AND PLANB_LLM_MMARCO_TEST_MODEL)
        # The evaluation executable owns a separate build of Search. The
        # app's search library never receives the evaluation definition.
        add_executable(search_retrieval_eval tests/search_retrieval_eval.cpp ${search_sources})
        target_include_directories(search_retrieval_eval PRIVATE include src "${planb_ai_private_headers}")
        target_compile_definitions(search_retrieval_eval PRIVATE ${search_definitions}
            PLANB_SEARCH_EVALUATE_UNQUALIFIED_AI)
        if(PLANB_SEARCH_JOINT_QUALIFIED)
            target_compile_definitions(search_retrieval_eval PRIVATE PLANB_TEST_REQUIRE_JOINT_GATES)
        endif()
        target_link_libraries(search_retrieval_eval PRIVATE PlanB::AI ${search_dependencies})
        add_executable(search_retrieval_release tests/search_retrieval_eval.cpp)
        target_link_libraries(search_retrieval_release PRIVATE PlanB::Search PlanB::AI Threads::Threads)
        set_target_properties(search_retrieval_eval search_retrieval_release PROPERTIES CXX_EXTENSIONS OFF)
        set(retrieval_inputs "${ort_runtime}" "${PLANB_LLM_E5_INT8_TEST_MODEL}"
            "${PLANB_LLM_MMARCO_TEST_MODEL}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
        if(WIN32)
            target_link_libraries(search_retrieval_eval PRIVATE psapi)
            target_link_libraries(search_retrieval_release PRIVATE psapi)
        endif()
        foreach(version IN ITEMS v1 v2 joint-v2 joint-v3 release)
            set(test_target search_retrieval_eval)
            if(version STREQUAL "v1")
                set(test_name sdk.retrieval-regression-v1)
            elseif(version STREQUAL "release")
                set(test_name sdk.retrieval-release-fallback)
                set(test_target search_retrieval_release)
            elseif(version MATCHES "^joint-")
                set(test_name sdk.retrieval-${version})
            else()
                set(test_name sdk.retrieval-evaluation)
            endif()
            if(WIN32 AND PLANB_RECOLL_BUNDLE_ZIP)
                add_test(NAME ${test_name} COMMAND ${CMAKE_COMMAND}
                    "-Dtest_exe=$<TARGET_FILE:${test_target}>"
                    "-Dtest_inputs=${retrieval_inputs};${version}"
                    "-Dbundle_zip=${PLANB_RECOLL_BUNDLE_ZIP}"
                    "-Dtest_dir=${CMAKE_CURRENT_BINARY_DIR}/recoll-evaluation-${version}-fixture"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/retrieval_evaluation.cmake")
            else()
                add_test(NAME ${test_name} COMMAND ${test_target} ${retrieval_inputs} ${version})
            endif()
            set_tests_properties(${test_name} PROPERTIES TIMEOUT 150)
            if(WIN32)
                set_tests_properties(${test_name} PROPERTIES ENVIRONMENT_MODIFICATION
                    "PATH=path_list_prepend:$<TARGET_FILE_DIR:ffssw>")
            endif()
        endforeach()
    endif()
    if(WIN32)
        set_tests_properties(sdk.content-contract sdk.content-protocol sdk.content-sync-state
            PROPERTIES ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:ffssw>")
        if(PLANB_RECOLL_BUNDLE_ZIP)
            foreach(case IN ITEMS bundle retrieval sync recovery)
                add_test(NAME sdk.content-${case} COMMAND ${CMAKE_COMMAND}
                    "-Dcase=${case}"
                    "-Dbundle_zip=${PLANB_RECOLL_BUNDLE_ZIP}"
                    "-Dtest_exe=$<TARGET_FILE:search_content_tests>"
                    "-Dffssw_dll=$<TARGET_FILE:ffssw>"
                    "-Dsemantic_runtime=${ort_runtime}"
                    "-Dsemantic_e5=${PLANB_LLM_E5_INT8_TEST_MODEL}"
                    "-Dtest_dir=${CMAKE_CURRENT_BINARY_DIR}/recoll-${case}-fixture"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/recoll_bundle.cmake")
                set_tests_properties(sdk.content-${case} PROPERTIES TIMEOUT 150)
            endforeach()
        endif()
    endif()
endif()

add_subdirectory(app)
