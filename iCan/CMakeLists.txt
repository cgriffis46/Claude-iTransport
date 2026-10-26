# iCan: CAN controllers behind one interface (inc/iCan.h).
#
#   inc/          iCan.h: frames, bit rate, modes, the controller's error state
#   mcp2515/      mcp2515: the Microchip MCP2515 over SPI (an iBlockTransport),
#                 header only; xmcp2515 (CMSIS-RTOS2); Mcp2515Regs.h
#   hw/stm32/     Stm32BxCan: an STM32's bxCAN through ST's HAL (sources the
#                 application compiles), xStm32BxCan, BxCanTiming.h
#   test/         host tests: simulated MCP2515s and bxCANs on a simulated bus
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

# --- ican_stm32: bxCAN through ST's HAL ------------------------------------------------
# Sources only: an STM32 application compiles hw/stm32/src/Stm32BxCan.cpp and
# Stm32CanItCallbacks.cpp itself (the callbacks override the HAL's weak
# ones), with its CubeMX main.h on the include path.
add_library(ican_stm32 INTERFACE)
target_include_directories(ican_stm32 INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/hw/stm32/inc)
target_link_libraries(ican_stm32 INTERFACE ican)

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

    # Stm32BxCan over ST's real HAL CAN driver, compiled as C++ for the PC
    # against a simulated bxCAN:
    #   git clone --branch v1.13.6 https://github.com/STMicroelectronics/stm32l4xx_hal_driver
    set(STM32L4_HAL_DIR "" CACHE PATH "stm32l4xx_hal_driver's folder, for bxcan_test")
    if(NOT STM32L4_HAL_DIR STREQUAL "")
        set_source_files_properties(${STM32L4_HAL_DIR}/Src/stm32l4xx_hal_can.c PROPERTIES LANGUAGE CXX)
        add_executable(bxcan_test
            test/bxcan_test.cpp
            hw/stm32/src/Stm32BxCan.cpp
            hw/stm32/src/Stm32CanItCallbacks.cpp
            test/stm32/sim/stm32_hal_sim.cpp
            ${STM32L4_HAL_DIR}/Src/stm32l4xx_hal_can.c
        )
        target_include_directories(bxcan_test BEFORE PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/test/stm32/sim
            ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
            ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
            ${STM32L4_HAL_DIR}/Inc
        )
        target_link_libraries(bxcan_test PRIVATE ican_stm32 mcp2515)
        add_test(NAME bxcan_test COMMAND bxcan_test)
    endif()

    # The CAN defines copied into the stand-in stm32l4xx.h, against ST's header:
    #   git clone https://github.com/STMicroelectronics/cmsis_device_l4
    set(STM32L4_CMSIS_DEVICE_DIR "" CACHE PATH "cmsis_device_l4's folder, for bxcan_defs_test")
    if(NOT STM32L4_CMSIS_DEVICE_DIR STREQUAL "")
        add_executable(bxcan_defs_test test/bxcan_defs_test.cpp)
        add_test(NAME bxcan_defs_test COMMAND bxcan_defs_test
            ${CMAKE_CURRENT_SOURCE_DIR}/test/stm32/sim/stm32l4xx.h
            ${STM32L4_CMSIS_DEVICE_DIR}/Include/stm32l476xx.h)
    endif()
endif()
