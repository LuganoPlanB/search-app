# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

set(PLANB_FFSSW_REVISION ce215845d1460da46f3935518f2fac97bb2a5c25)
set(PLANB_FFSSW_SHA256 7a492dcea40786c0e3a4bc1af825eda115eb6de7bc61abb060a97ac3255e0430)
# The build identifies this backend separately from libffssw's default 0.1.0 build.
set(PLANB_FFSSW_ARCHIVE "" CACHE FILEPATH "Pinned libffssw tar archive (see README.md)")
if(NOT EXISTS "${PLANB_FFSSW_ARCHIVE}" OR IS_DIRECTORY "${PLANB_FFSSW_ARCHIVE}")
    message(FATAL_ERROR "Supply the pinned libffssw tar through PLANB_FFSSW_ARCHIVE (see README.md)")
endif()
file(SHA256 "${PLANB_FFSSW_ARCHIVE}" ffssw_archive_hash)
if(NOT ffssw_archive_hash STREQUAL PLANB_FFSSW_SHA256)
    message(FATAL_ERROR "Wrong libffssw archive SHA256: ${ffssw_archive_hash}. Expected ${PLANB_FFSSW_SHA256}")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PLANB_FFSSW_ARCHIVE}")

option(FFSSW_ENABLE_REGEX "Enable libffssw's bounded regular expression subset" OFF)
if(FFSSW_ENABLE_REGEX)
    set(PLANB_FFSSW_VERSION 0.1.52770)
else()
    set(PLANB_FFSSW_VERSION 0.1.52769)
endif()
set(vendor_dir "${CMAKE_CURRENT_BINARY_DIR}/vendor/${PLANB_FFSSW_REVISION}")
set(PLANB_FFSSW_SOURCE "${vendor_dir}/libffssw")
file(ARCHIVE_EXTRACT INPUT "${PLANB_FFSSW_ARCHIVE}" DESTINATION "${vendor_dir}")

option(PLANB_LINUX_STATIC "Build static Linux SDK archives for musl" OFF)
function(planb_build_ffssw)
    set(BUILD_TESTING OFF)
    set(FFSSW_LINUX_STATIC "${PLANB_LINUX_STATIC}")
    # libffssw sets FFSSW_VERSION as a cache entry before its project() call.
    set(FFSSW_VERSION "${PLANB_FFSSW_VERSION}" CACHE STRING "Pinned backend build version" FORCE)
    add_subdirectory("${PLANB_FFSSW_SOURCE}" "${vendor_dir}/build" EXCLUDE_FROM_ALL)
endfunction()
planb_build_ffssw()
