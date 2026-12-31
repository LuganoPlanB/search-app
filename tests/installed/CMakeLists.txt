cmake_minimum_required(VERSION 3.25)
project(PlanBInstalledClients LANGUAGES C CXX)

enable_testing()
find_package(PlanBSearch 0.1.0 EXACT CONFIG REQUIRED PATHS "${PLANB_TEST_PREFIX}" NO_DEFAULT_PATH)

add_executable(installed_c engine.c)
target_compile_features(installed_c PRIVATE c_std_11)
set_target_properties(installed_c PROPERTIES C_EXTENSIONS OFF)
target_link_libraries(installed_c PRIVATE PlanB::Search)
add_test(NAME sdk.installed-c COMMAND installed_c)

add_executable(installed_cpp engine.cpp)
target_compile_features(installed_cpp PRIVATE cxx_std_20)
set_target_properties(installed_cpp PROPERTIES CXX_EXTENSIONS OFF)
target_compile_definitions(installed_cpp PRIVATE PLANB_TEST_EXPECT_REGEX=$<BOOL:${PLANB_TEST_EXPECT_REGEX}>)
target_link_libraries(installed_cpp PRIVATE PlanB::Search)
add_test(NAME sdk.installed-cpp COMMAND installed_cpp)

if(WIN32)
    set_tests_properties(sdk.installed-c sdk.installed-cpp PROPERTIES
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${PLANB_TEST_BIN_DIR}")
endif()
