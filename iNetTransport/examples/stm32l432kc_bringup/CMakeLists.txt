# The iNetTransport bring-up firmware for a NUCLEO-L432KC, built from the
# command line: W5500 Ethernet on SPI1, an ATWINC1500 Wi-Fi module on SPI1,
# or an ESP-AT Wi-Fi module on USART1, one per build. The sources, the build
# rules (bringup.cmake) and the guide (BRINGUP.md) are in the STM32CubeIDE
# project next to this one, ../stm32l432kc_atwin1500c_bringup; this builds
# the same firmware without CubeIDE. It needs the GNU Arm toolchain and ST's
# STM32CubeL4 package (the newest in ~/STM32Cube/Repository is found).
#
#   cmake -S . -B build -G "Unix Makefiles"     (or -G Ninja; not Visual Studio)
#   cmake --build build
#   -> build/inet_bringup.elf, .bin, .hex, .map
#
# Options:
#   -DBRINGUP_ETH=ON|OFF        W5500 (default ON)
#   -DBRINGUP_WIFI=ON|OFF       ESP-AT instead (with BRINGUP_ETH=OFF), -DESP_BAUD=115200
#   -DBRINGUP_WINC=ON|OFF       ATWINC1500 instead (with BRINGUP_ETH=OFF)
#   -DWIFI_SSID=... -DWIFI_PASS=...   for either Wi-Fi module (or the CubeIDE
#                               project's Core/Inc/wifi_secrets.h)
#   -DETH_DHCP=ON|OFF           static address otherwise: edit Core/Inc/config.h
#   -DSTM32CUBE_L4_DIR=...      the STM32Cube_FW_L4_V1.x.y folder, if not found
cmake_minimum_required(VERSION 3.20)

if(NOT CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/arm-none-eabi.cmake")
endif()

project(inet_bringup C CXX ASM)

option(BRINGUP_ETH  "W5500 Ethernet on SPI1" ON)
option(BRINGUP_WIFI "ESP-AT Wi-Fi on USART1" OFF)
option(BRINGUP_WINC "ATWINC1500 Wi-Fi on SPI1" OFF)

set(BRINGUP_TARGET inet_bringup)
set(BRINGUP_LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/STM32L432KCUx_FLASH.ld")
include("${CMAKE_CURRENT_SOURCE_DIR}/../stm32l432kc_atwin1500c_bringup/bringup.cmake")
