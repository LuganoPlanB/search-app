# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

file(SHA256 "${fixture}" digest)
file(SIZE "${fixture}" bytes)
execute_process(COMMAND "${CMAKE_COMMAND}" -E env "HF_TOKEN=synthetic-secret" "HF_HUB_OFFLINE=0"
    "LOCALAPPDATA=${scratch}/no-local-app-data" "XDG_DATA_HOME=${scratch}/no-data"
    "HF_HUB_CACHE=${scratch}/no-cache" "${driver}" "${mode}" "${fixture}" "${bytes}" "${digest}" "${scratch}"
    RESULT_VARIABLE result)
if(NOT result STREQUAL "0")
    message(FATAL_ERROR "Media integration ${mode} failed: ${result}")
endif()
