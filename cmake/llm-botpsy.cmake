# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

set(PLANB_LLM_LLAMA_ARCHIVE "" CACHE FILEPATH "Local pinned llama.cpp b12169 source archive")
set(PLANB_LLM_BOTPSY_TEST_MODEL "" CACHE FILEPATH "Local pinned BotPsy Q4_K_M test GGUF")

target_sources(planb-llm PRIVATE src/commands.cpp)
if(MSVC)
    set_source_files_properties(src/commands.cpp PROPERTIES COMPILE_OPTIONS /utf-8)
endif()
if(NOT PLANB_LLM_LLAMA_ARCHIVE)
    if(PLANB_LLM_BOTPSY_TEST_MODEL)
        message(FATAL_ERROR "BotPsy tests require the local pinned llama.cpp archive")
    endif()
    return()
endif()

file(SHA256 "${PLANB_LLM_LLAMA_ARCHIVE}" llama_sha256)
if(NOT llama_sha256 STREQUAL "fd8177ae66451a6d10b4e37c3b96471728244bfc3485174c3bf08e2c6759520a")
    message(FATAL_ERROR "llama.cpp archive failed its pinned SHA-256 check")
endif()
set(llama_root "${CMAKE_CURRENT_BINARY_DIR}/vendor")
set(llama_source "${llama_root}/llama.cpp-3ed7284f2d9e22b2d1a7d05c1416c00c5a9f0bc7")
file(ARCHIVE_EXTRACT INPUT "${PLANB_LLM_LLAMA_ARCHIVE}" DESTINATION "${llama_root}")

function(planb_add_llama)
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    set(CMAKE_C_VISIBILITY_PRESET hidden)
    set(CMAKE_CXX_VISIBILITY_PRESET hidden)
    set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
    set(BUILD_SHARED_LIBS OFF)
    foreach(option IN ITEMS
        LLAMA_BUILD_COMMON LLAMA_BUILD_TESTS LLAMA_BUILD_TOOLS LLAMA_BUILD_EXAMPLES
        LLAMA_BUILD_SERVER LLAMA_BUILD_APP LLAMA_BUILD_UI LLAMA_BUILD_MTMD LLAMA_CONNECT
        LLAMA_OPENSSL LLAMA_SUBPROCESS LLAMA_LLGUIDANCE LLAMA_USE_SYSTEM_GGML
        GGML_BUILD_TESTS GGML_BUILD_EXAMPLES GGML_NATIVE GGML_BACKEND_DL
        GGML_CPU_ALL_VARIANTS GGML_OPENMP GGML_OPENMP_FETCH GGML_ACCELERATE GGML_BLAS
        GGML_LLAMAFILE GGML_CPU_KLEIDIAI GGML_CPU_HBM GGML_SSE42 GGML_AVX GGML_AVX2
        GGML_AVX512 GGML_AVX512_VBMI GGML_AVX512_VNNI GGML_AVX512_BF16 GGML_AVX_VNNI
        GGML_BMI2 GGML_FMA GGML_F16C GGML_AMX_TILE GGML_AMX_INT8 GGML_AMX_BF16
        GGML_CUDA GGML_MUSA GGML_HIP GGML_VULKAN GGML_WEBGPU GGML_ZDNN GGML_VIRTGPU
        GGML_METAL GGML_RPC GGML_SYCL GGML_OPENVINO GGML_OPENCL GGML_HEXAGON GGML_ZENDNN)
        set(${option} OFF)
    endforeach()
    set(GGML_CPU ON)
    set(GGML_CPU_ARM_ARCH "")
    add_subdirectory("${llama_source}" "${llama_root}/llama-build" EXCLUDE_FROM_ALL)
endfunction()
planb_add_llama()

# Upstream places its public build-tree header directory directly on the
# target. The SDK's installed static dependencies only carry link usage.
set_property(TARGET llama PROPERTY INTERFACE_INCLUDE_DIRECTORIES "$<BUILD_INTERFACE:${llama_source}/include>")
foreach(target IN ITEMS llama ggml ggml-base ggml-cpu)
    set_target_properties(${target} PROPERTIES
        EXPORT_NAME "LLM-${target}" OUTPUT_NAME "planb-${target}" PUBLIC_HEADER "")
endforeach()
target_sources(planb-llm PRIVATE src/botpsy.cpp)
target_compile_definitions(planb-llm PRIVATE PLANB_LLM_BOTPSY)
target_link_libraries(planb-llm PRIVATE llama)
install(TARGETS llama ggml ggml-base ggml-cpu EXPORT PlanBLLMTargets)
install(FILES "${llama_source}/LICENSE" DESTINATION "${CMAKE_INSTALL_DATADIR}/planb-llm/llama.cpp")
