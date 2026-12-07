# iAuth: users and passwords shared by a device's ways in (the serial
# terminal's xShell, the web server's WebAuth). Platform-free C++: no RTOS,
# no heap, no mbedTLS. SHA-256 is iRadio's header-only one (IRADIO_DIR).
#
#   cmake -S iAuth -B build -DSENSOR_FW_BUILD_TESTS=ON
#   cmake --build build && ctest --test-dir build
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.16)
    project(iauth LANGUAGES CXX)
    option(SENSOR_FW_BUILD_TESTS "Build the host tests" OFF)
    if(SENSOR_FW_BUILD_TESTS)
        enable_testing()
    endif()
endif()

set(IRADIO_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../iRadio CACHE PATH "The iRadio folder (crypto/inc/Sha256.h)")

if(NOT TARGET iauth)
    add_library(iauth STATIC
        src/AuthUser.cpp src/Pbkdf2.cpp src/UserTable.cpp src/PasswordCheck.cpp src/UserStore.cpp)
    target_include_directories(iauth PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc ${IRADIO_DIR}/crypto/inc)
    target_compile_features(iauth PUBLIC cxx_std_14)
    set_target_properties(iauth PROPERTIES
        ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/lib)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(iauth PRIVATE -Wall -Wextra)
    endif()
endif()

if(SENSOR_FW_BUILD_TESTS AND NOT TARGET auth_test)
    add_executable(auth_test test/auth_test.cpp)
    target_link_libraries(auth_test PRIVATE iauth)
    target_compile_options(auth_test PRIVATE -Wall -Wextra)
    add_test(NAME auth_test COMMAND auth_test)
    set_tests_properties(auth_test PROPERTIES TIMEOUT 60)
endif()
