# A MeshCore node on a RAK11310 (RP2040 + SX1262) with the Pico SDK, no
# RTOS: the iRadio sx126x driver on itransport's PicoSpiBlockTransport,
# meshcore::Node in the main loop. See src/main.cpp.
#
# Build (Pico SDK 2.1.1 checked; the GNU Arm toolchain on PATH):
#   cmake -B build -DPICO_SDK_PATH=<pico-sdk> -DPICO_BOARD=pico iRadio/examples/pico/rak11310_meshcore
#   cmake --build build
# PICO_BOARD=pico: the SDK has no RAK11300 board file (the module has
# 2 MB of flash, as the Pico; its flash chip and boot stage are not
# checked here).
cmake_minimum_required(VERSION 3.13)
include(${PICO_SDK_PATH}/external/pico_sdk_import.cmake)
project(rak11310_meshcore C CXX ASM)
set(CMAKE_CXX_STANDARD 14)
pico_sdk_init()

# The repository's root, four folders up; iRadio adds itransport, which
# builds PicoTransportLibrary for SENSOR_FW_HARDWARE=RP2040.
get_filename_component(REPO ${CMAKE_CURRENT_SOURCE_DIR}/../../../.. ABSOLUTE)
set(SENSOR_FW_HARDWARE RP2040 CACHE STRING "" FORCE)
set(ITRANSPORT_BUILD_WIRINGPI OFF CACHE BOOL "" FORCE)
add_subdirectory(${REPO}/iRadio iradio)

add_executable(rak11310_meshcore src/main.cpp)
target_compile_options(rak11310_meshcore PRIVATE -Wall -Wextra)
target_link_libraries(rak11310_meshcore PRIVATE
    sx126x meshcore PicoTransportLibrary
    pico_stdlib pico_rand hardware_spi hardware_gpio)
# The console on UART0 (GPIO 0/1: the WisBlock base's UART); USB needs
# the SDK's tinyusb submodule.
pico_enable_stdio_uart(rak11310_meshcore 1)
pico_enable_stdio_usb(rak11310_meshcore 0)
pico_add_extra_outputs(rak11310_meshcore)
