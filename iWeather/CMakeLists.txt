# iWeather: a weather station's own logic, above the drivers.
#
#   rain/         the tipping-bucket rain gauge (Claude-WX rain_gauge, 0.01"
#                 a tip): the reed switch's debounce and tip total, rain
#                 rate, a monthly log of every tip on any file store
#                 (LittleFsRainStore for LittleFS on SPI NOR), the report and
#                 time sync sent over MeshCore, when to report, and the
#                 gateway's last hour / today from the totals
#                 (weather_rain); xRainLogger, the interrupt and the logger
#                 task on native FreeRTOS (header only)
#
# Pure C++; needs only isensor's RtcDate.h (ISENSOR_DIR/inc). The LittleFS
# store and its test need iNetTransport's storage/ (INET_DIR) and a LittleFS
# tree (LITTLEFS_DIR).
#
#   cmake -B build -DSENSOR_FW_BUILD_TESTS=ON [-DLITTLEFS_DIR=<littlefs v2.9>]
#   cmake --build build && ctest --test-dir build
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.16)
    project(iweather LANGUAGES C CXX)

    option(SENSOR_FW_BUILD_TESTS "Build the host tests (no hardware, HAL or RTOS needed)" OFF)
    if(SENSOR_FW_BUILD_TESTS)
        enable_testing()
    endif()
endif()

set(ISENSOR_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../isensor
    CACHE PATH "The isensor folder (for RtcDate.h)")
set(INET_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../iNetTransport
    CACHE PATH "The iNetTransport folder (for LittleFsNor and SpiNorFlash)")
set(ITRANSPORT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../iTransport/itransport
    CACHE PATH "The itransport folder (for iBlockTransport.h)")
set(LITTLEFS_DIR "" CACHE PATH "A LittleFS source tree (2.9 or later), for LittleFsRainStore")
set(FREERTOS_INCLUDE_DIRS "" CACHE STRING "FreeRTOS include directories, for xRainLogger.h")

set(IWEATHER_LIB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/lib)

add_subdirectory(rain)
