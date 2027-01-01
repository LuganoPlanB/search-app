# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.25)
include(../cmake/version.cmake)
project(PlanBSearchApp VERSION ${PLANB_VERSION} LANGUAGES CXX)

include(GNUInstallDirs)
include(CTest)
find_package(PlanBSearch ${PROJECT_VERSION} EXACT CONFIG REQUIRED)
file(REAL_PATH "${PlanBSearch_DIR}/../../.." sdk_prefix)
find_package(PlanBLLM ${PROJECT_VERSION} EXACT CONFIG REQUIRED)
file(REAL_PATH "${PlanBSearch_DIR}/../PlanBLLM" sdk_llm_dir)
file(REAL_PATH "${PlanBLLM_DIR}" llm_dir)
if(NOT llm_dir STREQUAL sdk_llm_dir)
    message(FATAL_ERROR "Use PlanBSearch and PlanBLLM from the same installed SDK")
endif()

add_executable(planb-search-app main.cpp cli.cpp)
target_compile_features(planb-search-app PRIVATE cxx_std_20)
set_target_properties(planb-search-app PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(planb-search-app PRIVATE PlanB::Search PlanB::LLM Threads::Threads)
option(PLANB_BUILD_DESKTOP "Build the native search workspace" ${WIN32})
if(PLANB_BUILD_DESKTOP)
    include(desktop/dependencies.cmake)
    add_library(planb-gui STATIC gui/progress.cpp gui/theme.cpp)
    target_compile_features(planb-gui PUBLIC cxx_std_20)
    set_target_properties(planb-gui PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(planb-gui PUBLIC imkit::imkit)
    add_library(planb-desktop STATIC desktop/application.cpp desktop/picker.cpp desktop/search.cpp
        desktop/details.cpp desktop/local_config.cpp desktop/providers.cpp)
    target_compile_features(planb-desktop PUBLIC cxx_std_20)
    set_target_properties(planb-desktop PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(planb-desktop PUBLIC planb-desktop-dependencies planb-gui PlanB::Search PlanB::LLM Threads::Threads)
    if(WIN32)
        target_link_libraries(planb-desktop PRIVATE shell32)
        target_compile_definitions(planb-desktop PRIVATE NOMINMAX)
    endif()
    if(MSVC)
        target_compile_options(planb-desktop PRIVATE /W4 /utf-8 /permissive-)
    else()
        target_compile_options(planb-desktop PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    target_compile_definitions(planb-search-app PRIVATE PLANB_BUILD_DESKTOP)
    target_link_libraries(planb-search-app PRIVATE planb-desktop)
endif()
if(MSVC)
    target_compile_options(planb-search-app PRIVATE /W4 /utf-8 /permissive-)
else()
    target_compile_options(planb-search-app PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(MINGW)
    target_link_options(planb-search-app PRIVATE -municode)
endif()
if(WIN32)
    target_compile_definitions(planb-search-app PRIVATE NOMINMAX)
    enable_language(RC)
    configure_file(version.rc.in version.rc @ONLY)
    target_sources(planb-search-app PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/version.rc")
    add_custom_command(TARGET planb-search-app POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${PlanBSearch_RUNTIME_DLLS} "$<TARGET_FILE_DIR:planb-search-app>"
        VERBATIM)
    install(FILES ${PlanBSearch_RUNTIME_DLLS} DESTINATION ${CMAKE_INSTALL_BINDIR})
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT PLANB_LINUX_STATIC)
    set_target_properties(planb-search-app PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
    # The search DLL/DSO owns its FFSSW dependency. Keep the SDK SONAME links.
    get_target_property(sdk_configs PlanB::Search IMPORTED_CONFIGURATIONS)
    list(GET sdk_configs 0 sdk_config)
    get_target_property(sdk_search PlanB::Search IMPORTED_LOCATION_${sdk_config})
    cmake_path(GET sdk_search PARENT_PATH sdk_lib_dir)
    file(GLOB sdk_dsos "${sdk_lib_dir}/libffssw.so*" "${sdk_lib_dir}/libplanb-search.so*")
    install(FILES ${sdk_dsos} DESTINATION ${CMAKE_INSTALL_LIBDIR})
endif()
install(FILES ../LICENSE ../NOTICE DESTINATION "${CMAKE_INSTALL_DATADIR}/planb-search")
install(TARGETS planb-search-app RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../docs/cli.md"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/planb-search-app")
install(DIRECTORY "${sdk_prefix}/share/planb-search/libffssw"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/planb-search")
install(FILES "${sdk_prefix}/share/planb-search/backend-provenance.txt"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/planb-search")
install(DIRECTORY "${sdk_prefix}/share/planb-llm"
    DESTINATION "${CMAKE_INSTALL_DATADIR}" FILES_MATCHING
    PATTERN "LICENSE" PATTERN "NOTICE" PATTERN "ThirdPartyNotices.txt")

if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_executable(planb-cli-sdk-reference ../tests/cli_sdk_reference.cpp)
    target_compile_features(planb-cli-sdk-reference PRIVATE cxx_std_20)
    set_target_properties(planb-cli-sdk-reference PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(planb-cli-sdk-reference PRIVATE PlanB::Search PlanB::LLM)
    add_dependencies(planb-cli-sdk-reference planb-search-app)
    if(MINGW)
        target_link_options(planb-cli-sdk-reference PRIVATE -municode)
    endif()

    set(cases script-contract cancellation absent-providers parity-portable)
    set(PLANB_CLI_PARITY_ONNX_RUNTIME "" CACHE FILEPATH "Pinned ONNX runtime for CPU client tests")
    set(PLANB_CLI_PARITY_MODEL_DIR "" CACHE PATH "Publisher model directory for CPU client tests")
    if(PLANB_CLI_PARITY_ONNX_RUNTIME AND PLANB_CLI_PARITY_MODEL_DIR)
        list(APPEND cases semantic-exclusions)
    endif()
    if(WIN32)
        set(PLANB_CLI_PARITY_RECOLL_BUNDLE "" CACHE PATH "Native parity fixture Plan A Recoll bundle")
        if(PLANB_CLI_PARITY_RECOLL_BUNDLE)
            list(APPEND cases parity-recoll)
        endif()
        if(PLANB_CLI_PARITY_ONNX_RUNTIME OR PLANB_CLI_PARITY_MODEL_DIR)
            if(NOT PLANB_CLI_PARITY_RECOLL_BUNDLE OR NOT PLANB_CLI_PARITY_ONNX_RUNTIME OR NOT PLANB_CLI_PARITY_MODEL_DIR)
                message(FATAL_ERROR "CPU parity uses the Recoll bundle, ONNX runtime and model directory together")
            endif()
            list(APPEND cases parity-cpu)
        endif()
    endif()
    foreach(case IN LISTS cases)
        set(native_inputs)
        if(case MATCHES "^parity-(recoll|cpu)$")
            list(APPEND native_inputs "--recoll-bundle=${PLANB_CLI_PARITY_RECOLL_BUNDLE}")
        endif()
        if(case STREQUAL "parity-cpu" OR case STREQUAL "semantic-exclusions")
            list(APPEND native_inputs "--onnx-runtime=${PLANB_CLI_PARITY_ONNX_RUNTIME}"
                "--model-dir=${PLANB_CLI_PARITY_MODEL_DIR}")
        endif()
        add_test(NAME cli.${case} COMMAND "${Python3_EXECUTABLE}" -I
            "${CMAKE_CURRENT_SOURCE_DIR}/../tests/cli_contract.py" "${case}"
            --cmake "${CMAKE_COMMAND}" --build "${CMAKE_CURRENT_BINARY_DIR}"
            --config "$<CONFIG>" --bindir "${CMAKE_INSTALL_BINDIR}"
            --datadir "${CMAKE_INSTALL_DATADIR}"
            --exe "$<TARGET_FILE_NAME:planb-search-app>"
            --sdk-reference "$<TARGET_FILE:planb-cli-sdk-reference>" ${native_inputs})
        set_tests_properties(cli.${case} PROPERTIES TIMEOUT 180)
    endforeach()

    if(PLANB_BUILD_DESKTOP)
        add_executable(planb-gui-components ../tests/gui_components.cpp)
        target_link_libraries(planb-gui-components PRIVATE planb-gui planb-imgui-sdl)
        if(MSVC)
            target_compile_options(planb-gui-components PRIVATE /utf-8)
        endif()
        add_test(NAME desktop.gui-components COMMAND planb-gui-components
            "${CMAKE_CURRENT_BINARY_DIR}/desktop-captures/gui-components.bmp")
        set_tests_properties(desktop.gui-components PROPERTIES TIMEOUT 20
            ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software")
        add_executable(planb-desktop-journey ../tests/desktop_journey.cpp)
        target_link_libraries(planb-desktop-journey PRIVATE planb-desktop)
        add_dependencies(planb-desktop-journey planb-search-app)
        if(MSVC)
            target_compile_options(planb-desktop-journey PRIVATE /utf-8)
        endif()
        set(desktop_environment "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software;XDG_DATA_HOME=${CMAKE_CURRENT_BINARY_DIR}/desktop-model-fixture;LOCALAPPDATA=${CMAKE_CURRENT_BINARY_DIR}/desktop-model-fixture;HF_HUB_CACHE=${CMAKE_CURRENT_BINARY_DIR}/desktop-model-fixture/hub")
        if("semantic-exclusions" IN_LIST cases)
            add_test(NAME desktop.semantic-exclusions COMMAND planb-desktop-journey
                semantic-exclusions "${PLANB_CLI_PARITY_ONNX_RUNTIME}" "${PLANB_CLI_PARITY_MODEL_DIR}")
            set_tests_properties(desktop.semantic-exclusions PROPERTIES TIMEOUT 90
                ENVIRONMENT "${desktop_environment};HF_HUB_OFFLINE=1")
        endif()
        foreach(viewport IN ITEMS 1120x760 640x720)
            string(REPLACE "x" ";" dimensions "${viewport}")
            foreach(scale IN ITEMS 100 200)
                set(case "${viewport}-${scale}")
                add_test(NAME "desktop.search.${case}" COMMAND planb-desktop-journey
                    "${CMAKE_CURRENT_BINARY_DIR}/desktop-captures/${case}" ${dimensions} ${scale})
                add_test(NAME "desktop.details.${case}" COMMAND planb-desktop-journey
                    "${CMAKE_CURRENT_BINARY_DIR}/desktop-captures/details-${case}" ${dimensions} ${scale} details)
                set_tests_properties("desktop.search.${case}" "desktop.details.${case}" PROPERTIES TIMEOUT 45
                    ENVIRONMENT "${desktop_environment}")
            endforeach()
        endforeach()
    endif()
endif()

if(WIN32 AND PLANB_BUILD_DESKTOP)
    set(packaging "${CMAKE_CURRENT_SOURCE_DIR}/../packaging/windows")
    set(stage "${CMAKE_CURRENT_BINARY_DIR}/installer-payload")
    add_custom_target(win-installer
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${stage}"
        COMMAND "${CMAKE_COMMAND}" --install "${CMAKE_CURRENT_BINARY_DIR}" --config "$<CONFIG>" --prefix "${stage}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${sdk_prefix}/bin/onnxruntime.dll" "${sdk_prefix}/bin/onnxruntime_providers_shared.dll" "${stage}/bin"
        COMMAND pwsh -NoProfile -File "${packaging}/build-installer.ps1"
            -Payload "${stage}" -Output "${CMAKE_CURRENT_BINARY_DIR}/../assets" -Version "${PROJECT_VERSION}"
        DEPENDS planb-search-app VERBATIM)
endif()
