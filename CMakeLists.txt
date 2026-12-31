cmake_minimum_required(VERSION 3.25)
project(PlanBSearch VERSION 0.1.0 DESCRIPTION "PlanB Search SDK" LANGUAGES C CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)
option(PLANB_BUILD_SEARCH "Build the search SDK and its backend" ON)
include(cmake/llm.cmake)
if(PLANB_BUILD_SEARCH)
    include(cmake/ffssw.cmake)
endif()
if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
    if(PLANB_BUILD_SEARCH)
        set(installed_test sdk.installed-consumers)
    else()
        set(installed_test llm.installed-consumer)
    endif()
    configure_file(tests/installed.cmake.in tests/installed.cmake @ONLY)
    add_test(NAME ${installed_test} COMMAND ${CMAKE_COMMAND}
        "-Dconfig=$<CONFIG>" "-Dinstall_bindir=${CMAKE_INSTALL_BINDIR}"
        -P "${CMAKE_CURRENT_BINARY_DIR}/tests/installed.cmake")
    set_tests_properties(${installed_test} PROPERTIES TIMEOUT 150)
endif()
if(NOT PLANB_BUILD_SEARCH)
    return()
endif()
find_package(Threads REQUIRED)

add_library(planb-search SHARED src/search.cpp src/content.cpp src/recoll_response.cpp
    src/sync_state.cpp src/hybrid.cpp src/hybrid_merge.cpp src/hybrid_progress.cpp src/hybrid_sources.cpp)
add_library(PlanB::Search ALIAS planb-search)
target_compile_features(planb-search PRIVATE cxx_std_20)
target_compile_definitions(planb-search PRIVATE PLANB_SEARCH_BUILDING_DLL
    "PLANB_FFSSW_VERSION=\"${PLANB_FFSSW_VERSION}\"")
if(FFSSW_ENABLE_REGEX)
    target_compile_definitions(planb-search PRIVATE PLANB_SEARCH_ENABLE_REGEX)
endif()
target_include_directories(planb-search PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(planb-search PRIVATE ffssw Threads::Threads)
set_target_properties(planb-search PROPERTIES
    EXPORT_NAME Search VERSION ${PROJECT_VERSION} SOVERSION 1
    CXX_EXTENSIONS OFF CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
if(WIN32)
    target_sources(planb-search PRIVATE src/recoll_windows.cpp src/sync_windows.cpp)
    target_link_libraries(planb-search PRIVATE bcrypt)
    enable_language(RC)
    configure_file(cmake/version.rc.in version.rc @ONLY)
    target_sources(planb-search PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/version.rc")
    target_link_options(planb-search PRIVATE /PDBALTPATH:planb-search.pdb)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(export_map "${CMAKE_CURRENT_SOURCE_DIR}/cmake/search.exports")
    target_link_options(planb-search PRIVATE "LINKER:--no-undefined"
        "LINKER:--version-script=${export_map}")
    set_property(TARGET planb-search APPEND PROPERTY LINK_DEPENDS "${export_map}")
    set_target_properties(planb-search PROPERTIES INSTALL_RPATH "$ORIGIN")
endif()

set(package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/PlanBSearch")
install(TARGETS planb-search EXPORT PlanBSearchTargets)
install(TARGETS ffssw RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(FILES include/planb/search.h include/planb/search.hpp
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/planb)
install(FILES docs/search-api.md DESTINATION ${CMAKE_INSTALL_DATADIR}/planb-search)
install(FILES "${PLANB_FFSSW_SOURCE}/LICENSE" "${PLANB_FFSSW_SOURCE}/NOTICE"
    DESTINATION ${CMAKE_INSTALL_DATADIR}/planb-search/libffssw)
configure_file(cmake/backend-provenance.txt.in backend-provenance.txt @ONLY)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/backend-provenance.txt"
    DESTINATION ${CMAKE_INSTALL_DATADIR}/planb-search)
install(EXPORT PlanBSearchTargets NAMESPACE PlanB:: DESTINATION "${package_dir}")
configure_package_config_file(cmake/PlanBSearchConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/PlanBSearchConfig.cmake"
    INSTALL_DESTINATION "${package_dir}")
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/PlanBSearchConfigVersion.cmake"
    COMPATIBILITY SameMinorVersion)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/PlanBSearchConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/PlanBSearchConfigVersion.cmake" DESTINATION "${package_dir}")

if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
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
    target_compile_features(search_hybrid_merge_tests PRIVATE cxx_std_20)
    set_target_properties(search_hybrid_merge_tests PROPERTIES CXX_EXTENSIONS OFF)
    add_test(NAME sdk.hybrid-merge COMMAND search_hybrid_merge_tests)

    add_executable(search_hybrid_tests tests/search_hybrid.cpp src/hybrid_merge.cpp src/hybrid_progress.cpp)
    target_include_directories(search_hybrid_tests PRIVATE src)
    target_compile_features(search_hybrid_tests PRIVATE cxx_std_20)
    target_link_libraries(search_hybrid_tests PRIVATE PlanB::Search ffssw Threads::Threads)
    set_target_properties(search_hybrid_tests PROPERTIES CXX_EXTENSIONS OFF)
    foreach(mode IN ITEMS progressive cancellation names latency)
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
    if(WIN32)
        set_tests_properties(sdk.content-contract sdk.content-protocol sdk.content-sync-state
            PROPERTIES ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:ffssw>")
        set(PLANB_RECOLL_BUNDLE_ZIP "" CACHE FILEPATH "Pinned Plan A ZIP for native Recoll tests")
        if(PLANB_RECOLL_BUNDLE_ZIP)
            foreach(case IN ITEMS bundle retrieval sync recovery)
                add_test(NAME sdk.content-${case} COMMAND ${CMAKE_COMMAND}
                    "-Dcase=${case}"
                    "-Dbundle_zip=${PLANB_RECOLL_BUNDLE_ZIP}"
                    "-Dtest_exe=$<TARGET_FILE:search_content_tests>"
                    "-Dffssw_dll=$<TARGET_FILE:ffssw>"
                    "-Dsdk_dll=$<TARGET_FILE:planb-search>"
                    "-Dtest_dir=${CMAKE_CURRENT_BINARY_DIR}/recoll-${case}-fixture"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/recoll_bundle.cmake")
                set_tests_properties(sdk.content-${case} PROPERTIES TIMEOUT 150)
            endforeach()
        endif()
    endif()
endif()
