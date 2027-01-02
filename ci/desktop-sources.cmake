# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.25)
if(NOT SOURCE_DIR OR NOT OUTPUT_ARCHIVE)
    message(FATAL_ERROR "Supply SOURCE_DIR and OUTPUT_ARCHIVE")
endif()

file(MAKE_DIRECTORY "${SOURCE_DIR}")
function(planb_desktop_source name repository revision digest)
    set(archive "${SOURCE_DIR}/${name}.tar.gz")
    if(NOT EXISTS "${archive}")
        file(DOWNLOAD "https://codeload.github.com/${repository}/tar.gz/${revision}"
            "${archive}" EXPECTED_HASH "SHA256=${digest}" TLS_VERIFY ON TIMEOUT 300)
    endif()
    file(SHA256 "${archive}" observed)
    if(NOT observed STREQUAL digest)
        message(FATAL_ERROR "Unexpected SHA-256 for ${archive}")
    endif()
endfunction()
include("${CMAKE_CURRENT_LIST_DIR}/../app/desktop/sources.cmake")

execute_process(COMMAND "${CMAKE_COMMAND}" -E tar czf "${OUTPUT_ARCHIVE}"
    --format=gnutar sdl.tar.gz imgui.tar.gz clay.tar.gz imkit.tar.gz
    WORKING_DIRECTORY "${SOURCE_DIR}" COMMAND_ERROR_IS_FATAL ANY)
