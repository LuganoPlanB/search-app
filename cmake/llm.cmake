# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

add_library(planb-llm STATIC src/models.cpp src/model_digest.cpp src/model_install.cpp
    src/llm_embed.cpp src/llm_rerank.cpp)
add_library(PlanB::LLM ALIAS planb-llm)
target_compile_features(planb-llm PUBLIC cxx_std_20)
target_include_directories(planb-llm PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
set_target_properties(planb-llm PROPERTIES EXPORT_NAME LLM CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
set(PLANB_LLM_OPENSSL OFF)
find_package(Threads REQUIRED)
target_link_libraries(planb-llm PRIVATE Threads::Threads)
if(WIN32)
    target_sources(planb-llm PRIVATE src/model_http_windows.cpp)
    target_link_libraries(planb-llm PRIVATE bcrypt winhttp)
else()
    find_package(OpenSSL REQUIRED COMPONENTS Crypto)
    target_link_libraries(planb-llm PRIVATE OpenSSL::Crypto)
    set(PLANB_LLM_OPENSSL ON)
endif()

set(llm_package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/PlanBLLM")
include(cmake/llm-cpu.cmake)
include(cmake/llm-botpsy.cmake)
install(TARGETS planb-llm EXPORT PlanBLLMTargets)
install(FILES include/planb/models.hpp include/planb/llm.h include/planb/llm.hpp include/planb/commands.h
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/planb")
install(FILES docs/model-storage.md docs/cpu-inference.md docs/command-filters.md
    DESTINATION "${CMAKE_INSTALL_DATADIR}/planb-llm")
install(EXPORT PlanBLLMTargets NAMESPACE PlanB:: DESTINATION "${llm_package_dir}")
configure_package_config_file(cmake/PlanBLLMConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/PlanBLLMConfig.cmake" INSTALL_DESTINATION "${llm_package_dir}")
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/PlanBLLMConfigVersion.cmake"
    COMPATIBILITY SameMinorVersion)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/PlanBLLMConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/PlanBLLMConfigVersion.cmake" DESTINATION "${llm_package_dir}")

if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
    add_executable(planb_llm_c_test tests/llm_c_api.c)
    target_compile_features(planb_llm_c_test PRIVATE c_std_11)
    target_link_libraries(planb_llm_c_test PRIVATE PlanB::LLM)
    set_target_properties(planb_llm_c_test PROPERTIES C_EXTENSIONS OFF)
    add_test(NAME llm.c-api COMMAND planb_llm_c_test)
    set_tests_properties(llm.c-api PROPERTIES TIMEOUT 20)

    add_executable(planb_model_tests tests/models.cpp)
    target_link_libraries(planb_model_tests PRIVATE PlanB::LLM)
    set_target_properties(planb_model_tests PROPERTIES CXX_EXTENSIONS OFF)
    foreach(case IN ITEMS locations resolution import)
        add_test(NAME llm.model-${case} COMMAND planb_model_tests ${case})
        set_tests_properties(llm.model-${case} PROPERTIES TIMEOUT 20)
    endforeach()
    add_executable(planb_acquisition_tests tests/model_acquisition.cpp)
    target_include_directories(planb_acquisition_tests PRIVATE src)
    target_link_libraries(planb_acquisition_tests PRIVATE PlanB::LLM Threads::Threads)
    if(WIN32)
        target_link_libraries(planb_acquisition_tests PRIVATE ws2_32)
    endif()
    set_target_properties(planb_acquisition_tests PROPERTIES CXX_EXTENSIONS OFF)
    foreach(case IN ITEMS acquisition offline offline-hf offline-transformers)
        add_test(NAME llm.model-${case} COMMAND planb_acquisition_tests ${case})
        set_tests_properties(llm.model-${case} PROPERTIES TIMEOUT 45
            ENVIRONMENT "HF_HUB_OFFLINE=0;TRANSFORMERS_OFFLINE=0")
    endforeach()
    set_tests_properties(llm.model-offline-hf PROPERTIES ENVIRONMENT "HF_HUB_OFFLINE=yes;TRANSFORMERS_OFFLINE=0")
    set_tests_properties(llm.model-offline-transformers PROPERTIES ENVIRONMENT "HF_HUB_OFFLINE=0;TRANSFORMERS_OFFLINE=True")
endif()
