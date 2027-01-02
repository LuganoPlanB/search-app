# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

# These are the reviewed LuganoPlanB/ai-sdk v0.1.0 release assets
# (source revision b0eb123c1fce5d90e74d539425ccc8d4505dcab0).
set(PLANB_AI_VERSION 0.1.0)
set(PLANB_AI_SDK_DIR "" CACHE PATH "Directory containing the pinned PlanB AI release archives")
if(WIN32)
    set(ai_profile windows-x64)
    set(ai_digest 0b0fe7fa0dfedf975653e3e916e60f49c1f0b46658643076ab13dc7521e91529)
elseif(PLANB_LINUX_STATIC)
    set(ai_profile linux-musl-x64)
    set(ai_digest 0ec89b002a6a64976de7cdb355ba75ad10085d88818dea794eb4a2b65dfc7d38)
else()
    set(ai_profile linux-native-x64)
    set(ai_digest 4af9196599a80fa868987722b76b38efed2608591c9e90d632e475b1d1fff490)
endif()
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" ai_arch)
if(NOT ai_arch MATCHES "^(x86_64|amd64)$" OR NOT (WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    message(FATAL_ERROR "PlanB AI ${PLANB_AI_VERSION} provides Windows and Linux x64 archives")
endif()
if(NOT PLANB_AI_SDK_DIR)
    message(FATAL_ERROR "Set PLANB_AI_SDK_DIR to the pinned PlanB AI v${PLANB_AI_VERSION} archives (see README.md)")
endif()

function(planb_verify_ai_asset name expected)
    set(asset "${PLANB_AI_SDK_DIR}/${name}")
    if(NOT EXISTS "${asset}" OR IS_DIRECTORY "${asset}")
        message(FATAL_ERROR "Missing PlanB AI v${PLANB_AI_VERSION} asset: ${asset}")
    endif()
    file(SHA256 "${asset}" observed)
    if(NOT observed STREQUAL expected)
        message(FATAL_ERROR "Incorrect SHA-256 for ${asset}: ${observed}, expected ${expected}")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${asset}")
endfunction()

set(ai_package "planb-ai-sdk-${ai_profile}.zip")
set(ai_source "planb-ai-sdk-source.tar.gz")
planb_verify_ai_asset("${ai_package}" "${ai_digest}")
planb_verify_ai_asset("${ai_source}" 9d67146839ad7d2660adc8d8cf2fab1dd37e15ecbb4999e994ca163b15b82b44)
set(planb_ai_prefix "${CMAKE_CURRENT_BINARY_DIR}/vendor/planb-ai-${PLANB_AI_VERSION}/${ai_profile}")
file(ARCHIVE_EXTRACT INPUT "${PLANB_AI_SDK_DIR}/${ai_package}" DESTINATION "${planb_ai_prefix}")
# Search already uses these private seams for synchronous cancellation and
# Transcribe CLI verification. Read them from the exact source of the binary.
file(ARCHIVE_EXTRACT INPUT "${PLANB_AI_SDK_DIR}/${ai_source}" DESTINATION "${planb_ai_prefix}"
    PATTERNS ai-sdk/src/llm_internal.hpp ai-sdk/src/models_internal.hpp)
set(planb_ai_private_headers "${planb_ai_prefix}/ai-sdk/src")
set(PlanBAI_DIR "${planb_ai_prefix}/lib/cmake/PlanBAI")
find_package(PlanBAI ${PLANB_AI_VERSION} EXACT CONFIG REQUIRED
    PATHS "${PlanBAI_DIR}" NO_DEFAULT_PATH)

if(WIN32)
    set(ort_runtime "${planb_ai_prefix}/bin/onnxruntime.dll")
    set(ort_shared_runtime "${planb_ai_prefix}/bin/onnxruntime_providers_shared.dll")
elseif(NOT PLANB_LINUX_STATIC)
    set(ort_runtime "${planb_ai_prefix}/lib/planb-ai-sdk/libonnxruntime.so")
    set(ort_shared_runtime "${planb_ai_prefix}/lib/planb-ai-sdk/libonnxruntime_providers_shared.so")
endif()
