# iAudio: audio chips and where their data comes from.
#
#   inc/          iAudioSource.h (and MemoryAudioSource), AudioRing.h
#   vs1053/       vs1053: the VLSI VS1053b codec as a player (two
#                 iBlockTransports: SCI and SDI), xvs1053 (CMSIS-RTOS2)
#   test/         host tests on a simulated VS1053b
#
# Needs itransport's sensor_transport and isensor's SensorStateMachine.
# Built on its own, this file adds itransport from ITRANSPORT_DIR and finds
# SensorStateMachine.h in ISENSOR_DIR/inc.
#
#   cmake -B build -DSENSOR_FW_HARDWARE=HOST -DITRANSPORT_BUILD_WIRINGPI=OFF \
#         -DSENSOR_FW_BUILD_TESTS=ON
#   cmake --build build && ctest --test-dir build
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.16)
    project(iaudio LANGUAGES CXX)

    option(SENSOR_FW_BUILD_TESTS "Build the host tests (no hardware, HAL or RTOS needed)" OFF)
    if(SENSOR_FW_BUILD_TESTS)
        enable_testing()
    endif()
endif()

set(ITRANSPORT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../iTransport/itransport
    CACHE PATH "The itransport folder to build against")
set(ISENSOR_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../isensor
    CACHE PATH "The isensor folder (for SensorStateMachine.h)")

if(NOT TARGET sensor_transport)
    add_subdirectory(${ITRANSPORT_DIR} itransport)
endif()

if(NOT TARGET sensor_state_machine)
    add_library(sensor_state_machine INTERFACE)
    target_include_directories(sensor_state_machine INTERFACE ${ISENSOR_DIR}/inc)
    target_compile_features(sensor_state_machine INTERFACE cxx_std_17)
endif()

# --- audio_core (header only): iAudioSource, AudioRing --------------------------
add_library(audio_core INTERFACE)
target_include_directories(audio_core INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/inc)

# --- vs1053 ----------------------------------------------------------------------
add_library(vs1053 STATIC vs1053/src/vs1053.cpp)
target_include_directories(vs1053 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/vs1053/inc)
target_link_libraries(vs1053 PUBLIC audio_core sensor_transport sensor_state_machine)

if(SENSOR_FW_BUILD_TESTS)
    add_executable(vs1053_test test/vs1053_test.cpp)
    target_include_directories(vs1053_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
    )
    target_link_libraries(vs1053_test PRIVATE vs1053)
    add_test(NAME vs1053_test COMMAND vs1053_test)
endif()
