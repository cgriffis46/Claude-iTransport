# iCan: CAN controllers behind one interface (inc/iCan.h).
#
#   inc/          iCan.h: frames, bit rate, modes, the controller's error state
#   mcp2515/      mcp2515: the Microchip MCP2515 over SPI (an iBlockTransport),
#                 header only; xmcp2515 (CMSIS-RTOS2); Mcp2515Regs.h
#   test/         host tests: simulated MCP2515s on a simulated bus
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
    project(ican LANGUAGES CXX)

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

# --- ican (header only) ----------------------------------------------------------
add_library(ican INTERFACE)
target_include_directories(ican INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/inc)

# --- mcp2515 (header only) -------------------------------------------------------
add_library(mcp2515 INTERFACE)
target_include_directories(mcp2515 INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/mcp2515/inc)
target_link_libraries(mcp2515 INTERFACE ican sensor_transport sensor_state_machine)

if(SENSOR_FW_BUILD_TESTS)
    add_executable(mcp2515_test test/mcp2515_test.cpp)
    target_include_directories(mcp2515_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
    )
    target_link_libraries(mcp2515_test PRIVATE mcp2515)
    add_test(NAME mcp2515_test COMMAND mcp2515_test)

    # autowp's arduino-mcp2515 (MIT) against the simulated chip and this
    # driver: git clone https://github.com/autowp/arduino-mcp2515
    set(MCP2515_REF_DIR "" CACHE PATH "arduino-mcp2515's folder, for mcp2515_ref_test")
    if(NOT MCP2515_REF_DIR STREQUAL "")
        add_executable(mcp2515_ref_test test/mcp2515_ref_test.cpp ${MCP2515_REF_DIR}/mcp2515.cpp)
        # arduino-mcp2515's folder first: its mcp2515.h is the one meant by #include "mcp2515.h"
        target_include_directories(mcp2515_ref_test BEFORE PRIVATE
            ${MCP2515_REF_DIR}
            ${CMAKE_CURRENT_SOURCE_DIR}/test/ref
            ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
        )
        target_link_libraries(mcp2515_ref_test PRIVATE ican sensor_transport sensor_state_machine)
        add_test(NAME mcp2515_ref_test COMMAND mcp2515_ref_test)
    endif()
endif()
