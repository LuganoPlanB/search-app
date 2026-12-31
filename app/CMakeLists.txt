cmake_minimum_required(VERSION 3.25)
project(PlanBSearchApp VERSION 0.1.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(CTest)
find_package(PlanBSearch 0.1 CONFIG REQUIRED)
file(REAL_PATH "${PlanBSearch_DIR}/../../.." sdk_prefix)
find_package(PlanBLLM 0.1 CONFIG REQUIRED)
file(REAL_PATH "${PlanBSearch_DIR}/../PlanBLLM" sdk_llm_dir)
file(REAL_PATH "${PlanBLLM_DIR}" llm_dir)
if(NOT llm_dir STREQUAL sdk_llm_dir)
    message(FATAL_ERROR "Use PlanBSearch and PlanBLLM from the same installed SDK")
endif()

add_executable(planb-search-app main.cpp cli.cpp)
target_compile_features(planb-search-app PRIVATE cxx_std_20)
set_target_properties(planb-search-app PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(planb-search-app PRIVATE PlanB::Search PlanB::LLM Threads::Threads)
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
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set_target_properties(planb-search-app PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
    # The search DLL/DSO owns its FFSSW dependency. Keep the SDK SONAME links.
    get_target_property(sdk_configs PlanB::Search IMPORTED_CONFIGURATIONS)
    list(GET sdk_configs 0 sdk_config)
    get_target_property(sdk_search PlanB::Search IMPORTED_LOCATION_${sdk_config})
    cmake_path(GET sdk_search PARENT_PATH sdk_lib_dir)
    file(GLOB sdk_dsos "${sdk_lib_dir}/libffssw.so*" "${sdk_lib_dir}/libplanb-search.so*")
    install(FILES ${sdk_dsos} DESTINATION ${CMAKE_INSTALL_LIBDIR})
endif()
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
    if(WIN32)
        set(PLANB_CLI_PARITY_RECOLL_BUNDLE "" CACHE PATH "Native parity fixture Plan A Recoll bundle")
        set(PLANB_CLI_PARITY_ONNX_RUNTIME "" CACHE FILEPATH "Separately supplied pinned ONNX runtime for parity")
        set(PLANB_CLI_PARITY_MODEL_DIR "" CACHE PATH "Publisher model directory for CPU parity")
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
        if(case STREQUAL "parity-cpu")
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
endif()
