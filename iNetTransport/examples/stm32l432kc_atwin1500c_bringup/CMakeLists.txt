# The iNetTransport bring-up firmware for a NUCLEO-L432KC with an ATWINC1500
# Wi-Fi module on SPI1, as an STM32CubeIDE CMake project. See BRINGUP.md.
#
# CubeIDE runs, for the Debug configuration (Release likewise):
#   cmake -S . -B Debug -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Debug -DCMAKE_TOOLCHAIN_FILE=cubeide-gcc.cmake
#   cmake --build Debug
#   -> Debug/stm32l432kc_atwin1500c_bringup.elf, .bin, .hex, .map
#
# It needs the STM32CubeL4 package that CubeIDE downloads to
# ~/STM32Cube/Repository (bringup.cmake finds the newest there), and the
# network to join in Core/Inc/wifi_secrets.h (copy wifi_secrets.h.example).
# Options go in the project's C/C++ Build > CMake settings (or on the
# cmake line):
#   -DSTM32CUBE_L4_DIR=...      another STM32Cube_FW_L4_V1.x.y folder
#   -DWINC_SPI_PRESCALER=SPI_BAUDRATEPRESCALER_32   a slower SPI clock
#   -DBRINGUP_WINC=OFF -DBRINGUP_ETH=ON              the W5500 instead
#   -DBRINGUP_WINC=OFF -DBRINGUP_WIFI=ON -DBRINGUP_HMI=OFF   an ESP-AT module instead
#   -DBRINGUP_HMI=OFF                                no OLED and sensor on I2C1
# The same firmware builds from the command line in ../stm32l432kc_bringup.
cmake_minimum_required(VERSION 3.20)

if(NOT CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/cubeide-gcc.cmake")
endif()

project(stm32l432kc_atwin1500c_bringup C CXX ASM)

option(BRINGUP_ETH  "W5500 Ethernet on SPI1" OFF)
option(BRINGUP_WIFI "ESP-AT Wi-Fi on USART1" OFF)
option(BRINGUP_WINC "ATWINC1500 Wi-Fi on SPI1" ON)
option(BRINGUP_HMI  "SSD1306 OLED + LPS35HW on I2C1 (PA9/PA10), with the HMI" ON)

set(BRINGUP_TARGET ${PROJECT_NAME})
set(BRINGUP_LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/STM32L432KCUX_FLASH.ld")
include("${CMAKE_CURRENT_SOURCE_DIR}/bringup.cmake")
