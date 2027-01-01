# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.25)
project(PlanBSearchExamples LANGUAGES C CXX)
include(CTest)
find_package(PlanBSearch CONFIG REQUIRED)

add_executable(planb_example_c engine.c)
target_compile_features(planb_example_c PRIVATE c_std_11)
set_target_properties(planb_example_c PROPERTIES C_EXTENSIONS OFF)
target_link_libraries(planb_example_c PRIVATE PlanB::Search)

add_executable(planb_example_filters filters.cpp)
target_compile_features(planb_example_filters PRIVATE cxx_std_20)
set_target_properties(planb_example_filters PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(planb_example_filters PRIVATE PlanB::Search)
option(PLANB_EXAMPLE_BOTPSY "Enable optional BotPsy query proposals" OFF)
if(PLANB_EXAMPLE_BOTPSY)
    find_package(PlanBLLM CONFIG REQUIRED)
    target_compile_definitions(planb_example_filters PRIVATE PLANB_EXAMPLE_BOTPSY)
    target_link_libraries(planb_example_filters PRIVATE PlanB::LLM)
endif()

add_executable(planb_example_media media.cpp)
target_compile_features(planb_example_media PRIVATE cxx_std_20)
set_target_properties(planb_example_media PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(planb_example_media PRIVATE PlanB::Search)

if(WIN32)
    foreach(client IN ITEMS planb_example_c planb_example_filters planb_example_media)
        add_custom_command(TARGET ${client} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                ${PlanBSearch_RUNTIME_DLLS} "$<TARGET_FILE_DIR:${client}>"
            VERBATIM)
    endforeach()
endif()

if(BUILD_TESTING)
    add_test(NAME sample.c-independent COMMAND planb_example_c)
    if(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(planb_example_reload reload.cpp)
        target_compile_features(planb_example_reload PRIVATE cxx_std_20)
        target_include_directories(planb_example_reload PRIVATE
            "$<TARGET_PROPERTY:PlanB::Search,INTERFACE_INCLUDE_DIRECTORIES>")
        target_link_libraries(planb_example_reload PRIVATE ${CMAKE_DL_LIBS})
        add_test(NAME sample.unload-reload COMMAND planb_example_reload "$<TARGET_FILE:PlanB::Search>")
    endif()
    set(scratch "${CMAKE_CURRENT_BINARY_DIR}/watched")
    file(MAKE_DIRECTORY "${scratch}/Reports" "${scratch}/Drafts")
    file(WRITE "${scratch}/Reports/quarterly.pdf" "synthetic name fixture\n")
    file(WRITE "${scratch}/Reports/quarterly.txt" "synthetic name fixture\n")
    file(WRITE "${scratch}/Drafts/quarterly.pdf" "synthetic name fixture\n")
    add_test(NAME sample.literal COMMAND planb_example_filters "${scratch}")
    if(PLANB_EXAMPLE_BOTPSY AND PLANB_EXAMPLE_BOTPSY_MODEL)
        add_test(NAME sample.botpsy COMMAND planb_example_filters "${scratch}" "${PLANB_EXAMPLE_BOTPSY_MODEL}")
        set_tests_properties(sample.botpsy PROPERTIES TIMEOUT 90)
    endif()
endif()
