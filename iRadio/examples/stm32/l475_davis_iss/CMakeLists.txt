# l475_davis_iss: a simulated Davis Vantage Pro2 ISS on a B-L475E-IOT01A
# (its SPSGRF-915 module, an ST SPIRIT1), for a Davis console. Bare metal.
# See README.md.
#
#   cmake -S . -B build -G "Unix Makefiles"     (or -G Ninja; not Visual Studio)
#   cmake --build build
#   -> build/l475_davis_iss.bin (drag it onto the board's DIS_L4IOT drive), .elf, .hex, .map
#
# Options:
#   -DISS_TX_ID=1..8          the transmitter ID the console listens for (default 1)
#   -DISS_DEBUG=0..3          made-up weather, to test a console (default 0: none; the board
#                             has no anemometer, rain gauge, UV or solar sensor, so they go
#                             out as "no sensor"):
#                             1  wind 2..18 mph turning, a rain tip every 3 minutes, UV, solar
#                             2  fixed: 50.0 F, 30 % RH, 10 mph from 90 degrees (+ level 1's rest)
#                             3  sweep: 30/50/70/90 F, 20/40/60/80 % RH, 5/10/15/20 mph,
#                                5 minutes each, repeated (+ level 1's rain, UV, solar)
#   -DSTM32CUBE_L4_DIR=...    the STM32Cube_FW_L4_V1.x.y folder (default: the newest in
#                             ~/STM32Cube/Repository), or its parts one by one:
#   -DSTM32_HAL_DIR=...       stm32l4xx_hal_driver (Inc/, Src/)
#   -DSTM32_CMSIS_DIR=...     CMSIS (Include/ with core_cm4.h)
#   -DSTM32_DEVICE_DIR=...    cmsis_device_l4 (Include/, Source/Templates/)
#
# The GNU Arm toolchain (arm-none-eabi-gcc) must be on PATH.
cmake_minimum_required(VERSION 3.20)

if(NOT CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/arm-none-eabi.cmake")
endif()

project(l475_davis_iss C CXX ASM)

set(ISS_TX_ID 1 CACHE STRING "Davis transmitter ID, 1..8")
set(ISS_DEBUG 0 CACHE STRING "Made-up weather: 0 none, 1 wind/rain/UV/solar, 2 fixed, 3 sweep")
set_property(CACHE ISS_DEBUG PROPERTY STRINGS 0 1 2 3)
if(NOT ISS_DEBUG MATCHES "^[0-3]$")
    message(FATAL_ERROR "ISS_DEBUG is 0..3, not \"${ISS_DEBUG}\"")
endif()
if(ISS_SWEEP OR ISS_FIXED_WEATHER)
    message(FATAL_ERROR "ISS_SWEEP and ISS_FIXED_WEATHER are gone: use -DISS_DEBUG=3 (sweep) or -DISS_DEBUG=2 (fixed), "
        "and remove them from the cache (-UISS_SWEEP -UISS_FIXED_WEATHER)")
endif()

# --- ST's package ---------------------------------------------------------------
set(STM32CUBE_L4_DIR "" CACHE PATH "STM32CubeL4 firmware package (STM32Cube_FW_L4_V1.x.y)")
set(_l4 "${STM32CUBE_L4_DIR}")
if(_l4 STREQUAL "")
    set(_found "")
    foreach(_home "$ENV{HOME}" "$ENV{USERPROFILE}")
        if(NOT _home STREQUAL "")
            file(TO_CMAKE_PATH "${_home}" _home)
            file(GLOB _pkgs LIST_DIRECTORIES true "${_home}/STM32Cube/Repository/STM32Cube_FW_L4_V*")
            foreach(_p ${_pkgs})
                if(IS_DIRECTORY "${_p}" AND EXISTS "${_p}/Drivers/STM32L4xx_HAL_Driver/Inc/stm32l4xx_hal.h")
                    list(APPEND _found "${_p}")
                endif()
            endforeach()
        endif()
    endforeach()
    if(_found)
        list(SORT _found COMPARE NATURAL ORDER DESCENDING)
        list(GET _found 0 _l4)
    endif()
endif()
foreach(_v STM32_HAL_DIR STM32_CMSIS_DIR STM32_DEVICE_DIR)
    set(${_v} "${${_v}}" CACHE PATH "")
endforeach()
if(STM32_HAL_DIR STREQUAL "")
    set(STM32_HAL_DIR "${_l4}/Drivers/STM32L4xx_HAL_Driver")
endif()
if(STM32_CMSIS_DIR STREQUAL "")
    set(STM32_CMSIS_DIR "${_l4}/Drivers/CMSIS")
endif()
if(STM32_DEVICE_DIR STREQUAL "")
    set(STM32_DEVICE_DIR "${STM32_CMSIS_DIR}/Device/ST/STM32L4xx")
endif()
if(NOT EXISTS "${STM32_HAL_DIR}/Inc/stm32l4xx_hal.h")
    message(FATAL_ERROR "STM32L4 HAL not found at \"${STM32_HAL_DIR}\": install the STM32Cube MCU Package "
        "for STM32L4 (CubeMX or CubeIDE) or give -DSTM32CUBE_L4_DIR=<path>/STM32Cube_FW_L4_V1.18.x")
endif()

set(REPO "${CMAKE_CURRENT_SOURCE_DIR}/../../../..")
set(IT "${REPO}/iTransport/itransport")
set(IR "${REPO}/iRadio")

set(CPU_FLAGS -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard)
set(DEFS USE_HAL_DRIVER STM32L475xx ITRANSPORT_DEBUG=0 ISS_TX_ID=${ISS_TX_ID} ISS_DEBUG=${ISS_DEBUG})
set(INCS
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/Inc"
    "${STM32_HAL_DIR}/Inc"
    "${STM32_DEVICE_DIR}/Include"
    "${STM32_CMSIS_DIR}/Include")

# --- ST's HAL and CMSIS, built as they come ---------------------------------------
set(HAL_MODULES hal hal_cortex hal_dma hal_dma_ex hal_exti hal_flash hal_flash_ex hal_flash_ramfunc
                hal_gpio hal_i2c hal_i2c_ex hal_iwdg hal_pwr hal_pwr_ex hal_rcc hal_rcc_ex hal_rtc hal_rtc_ex
                hal_spi hal_spi_ex hal_uart hal_uart_ex)
set(VENDOR_SOURCES
    "${STM32_DEVICE_DIR}/Source/Templates/system_stm32l4xx.c"
    "${STM32_DEVICE_DIR}/Source/Templates/gcc/startup_stm32l475xx.s")
foreach(_m ${HAL_MODULES})
    list(APPEND VENDOR_SOURCES "${STM32_HAL_DIR}/Src/stm32l4xx_${_m}.c")
endforeach()
add_library(iss_vendor STATIC ${VENDOR_SOURCES})
target_include_directories(iss_vendor PRIVATE ${INCS})
target_compile_definitions(iss_vendor PRIVATE ${DEFS})
target_compile_options(iss_vendor PRIVATE ${CPU_FLAGS} -Os -g -ffunction-sections -fdata-sections -w)

# --- the application: C++14, as STM32CubeIDE builds it --------------------------------
add_executable(l475_davis_iss
    Core/Src/main.cpp
    "${IT}/src/BusTransport.cpp"
    "${IT}/src/SpiBlockTransport.cpp"
    "${IT}/src/I2CTransport.cpp"
    "${IT}/hw/stm32/src/Stm32RtcClock.cpp"
    "${IT}/hw/stm32/src/Stm32SpiItCallbacks.cpp"   # the HAL's weak SPI callbacks: compiled here, never archived
    "${IT}/hw/stm32/src/Stm32I2CItCallbacks.cpp"   # and I2C's
    "${IR}/davis/src/DavisProtocol.cpp"
    "${IR}/davis/src/DavisIss.cpp")
set_target_properties(l475_davis_iss PROPERTIES SUFFIX ".elf" CXX_STANDARD 14 CXX_EXTENSIONS ON)
target_include_directories(l475_davis_iss PRIVATE ${INCS}
    "${IT}/inc" "${IT}/hw/stm32/inc" "${REPO}/isensor/inc" "${REPO}/isensor/hts221/inc"
    "${IR}/davis/inc" "${IR}/rfm69/inc" "${IR}/spirit1/inc")
target_compile_definitions(l475_davis_iss PRIVATE ${DEFS})
target_compile_options(l475_davis_iss PRIVATE ${CPU_FLAGS} -Os -g -ffunction-sections -fdata-sections
    -Wall -Wextra $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit>)
target_link_libraries(l475_davis_iss PRIVATE iss_vendor)
target_link_options(l475_davis_iss PRIVATE ${CPU_FLAGS} -T "${CMAKE_CURRENT_SOURCE_DIR}/STM32L475VGTX_FLASH.ld"
    --specs=nano.specs --specs=nosys.specs -Wl,--gc-sections -Wl,-Map=l475_davis_iss.map -Wl,--print-memory-usage)

add_custom_command(TARGET l475_davis_iss POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary l475_davis_iss.elf l475_davis_iss.bin
    COMMAND ${CMAKE_OBJCOPY} -O ihex l475_davis_iss.elf l475_davis_iss.hex
    COMMAND ${CMAKE_SIZE} l475_davis_iss.elf)
