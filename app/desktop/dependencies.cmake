# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

# Pinned build integration follows local-ai-transcribe/cmake/Desktop.cmake.
# See docs/desktop.md for provenance and offline build inputs.
enable_language(C)
include(FetchContent)
set(PLANB_DESKTOP_SOURCE_CACHE "" CACHE PATH "Directory containing the four pinned desktop source archives")
option(PLANB_DESKTOP_FETCH_DEPENDENCIES "Allow CMake to fetch pinned desktop dependencies" OFF)

function(planb_desktop_source name repository revision digest)
    if(PLANB_DESKTOP_SOURCE_CACHE)
        set(archive "${PLANB_DESKTOP_SOURCE_CACHE}/${name}.tar.gz")
        if(NOT EXISTS "${archive}")
            message(FATAL_ERROR "Missing desktop source archive: ${archive}")
        endif()
    elseif(PLANB_DESKTOP_FETCH_DEPENDENCIES)
        set(archive "https://codeload.github.com/${repository}/tar.gz/${revision}")
    else()
        message(FATAL_ERROR "Set PLANB_DESKTOP_SOURCE_CACHE for offline builds (see docs/desktop.md)")
    endif()
    set(subdir _populated_only)
    if(name STREQUAL "sdl")
        set(subdir .)
    endif()
    FetchContent_Declare(planb_${name} URL "${archive}" URL_HASH "SHA256=${digest}"
        SOURCE_SUBDIR "${subdir}" DOWNLOAD_EXTRACT_TIMESTAMP FALSE)
endfunction()

planb_desktop_source(sdl libsdl-org/SDL 4efb4a0d95e8187a77f2574d197e6843e483c5bf
    712c9ca459f1becf42fd141c5544f0ddb88050187430716049ea0c5d2cfb375e)
planb_desktop_source(imgui ocornut/imgui 367b2c24f399988ddafc0bb4628da0106bcc09be
    cdba129fe413cea6212a17980494cdd0e6a660b86a34fb00efb53567edf494b2)
planb_desktop_source(clay nicbarker/clay b25a31c1a152915cd7dd6796e6592273e5a10aac
    1cba69296adf4efb57dbabc46076f0d50912319ed703d372c655e6a45c47129d)
planb_desktop_source(imkit AokiMotohide/imgui-modern-kit 986d8d286a74fb7b2f724b9ef5d008af139aa887
    ca875b23461d90b9401ce77b1aea923c2530e6f19efe68ec4d9d89c9dc0b0230)

set(SDL_SHARED OFF)
set(SDL_STATIC ON)
set(SDL_TEST_LIBRARY OFF)
set(SDL_TESTS OFF)
set(SDL_EXAMPLES OFF)
set(SDL_INSTALL OFF)
set(SDL_AUDIO OFF)
set(SDL_CAMERA OFF)
set(SDL_GPU OFF)
set(SDL_HAPTIC OFF)
set(SDL_JOYSTICK OFF)
set(SDL_SENSOR OFF)
set(SDL_X11_XTEST OFF)
FetchContent_MakeAvailable(planb_sdl planb_imgui planb_clay planb_imkit)

add_library(planb-imgui STATIC
    "${planb_imgui_SOURCE_DIR}/imgui.cpp"
    "${planb_imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${planb_imgui_SOURCE_DIR}/imgui_widgets.cpp"
    "${planb_imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${planb_imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp")
target_include_directories(planb-imgui SYSTEM PUBLIC "${planb_imgui_SOURCE_DIR}")
add_library(planb-imgui-sdl STATIC
    "${planb_imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp"
    "${planb_imgui_SOURCE_DIR}/backends/imgui_impl_sdlrenderer3.cpp")
target_link_libraries(planb-imgui-sdl PUBLIC planb-imgui SDL3::SDL3-static)
set(IMKIT_IMGUI_TARGET planb-imgui)
add_subdirectory("${planb_imkit_SOURCE_DIR}" "${planb_imkit_BINARY_DIR}" EXCLUDE_FROM_ALL)

add_library(planb-desktop-dependencies INTERFACE)
target_link_libraries(planb-desktop-dependencies INTERFACE planb-imgui-sdl)
target_include_directories(planb-desktop-dependencies SYSTEM INTERFACE "${planb_clay_SOURCE_DIR}")

set(planb_fonts
    "${planb_imkit_SOURCE_DIR}/assets/fonts/Inter-Regular.ttf"
    "${planb_imkit_SOURCE_DIR}/assets/fonts/Inter-SemiBold.ttf"
    "${planb_imkit_SOURCE_DIR}/assets/fonts/Inter-OFL.txt"
    "${planb_imkit_SOURCE_DIR}/assets/fonts/NotoSansJP-Regular.otf"
    "${planb_imkit_SOURCE_DIR}/assets/fonts/NotoSansJP-OFL.txt")
add_custom_command(TARGET planb-search-app POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:planb-search-app>/fonts"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${planb_fonts} "$<TARGET_FILE_DIR:planb-search-app>/fonts"
    VERBATIM)
install(FILES ${planb_fonts} DESTINATION "${CMAKE_INSTALL_BINDIR}/fonts")
set(planb_desktop_doc "${CMAKE_INSTALL_DATADIR}/planb-search-app")
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../docs/desktop.md" DESTINATION "${planb_desktop_doc}")
install(FILES "${planb_sdl_SOURCE_DIR}/LICENSE.txt" DESTINATION "${planb_desktop_doc}" RENAME LICENSE.sdl)
install(FILES "${planb_clay_SOURCE_DIR}/LICENSE.md" DESTINATION "${planb_desktop_doc}" RENAME LICENSE.clay)
install(FILES "${planb_imgui_SOURCE_DIR}/LICENSE.txt" DESTINATION "${planb_desktop_doc}" RENAME LICENSE.imgui)
install(FILES "${planb_imkit_SOURCE_DIR}/LICENSE" DESTINATION "${planb_desktop_doc}" RENAME LICENSE.imkit)
