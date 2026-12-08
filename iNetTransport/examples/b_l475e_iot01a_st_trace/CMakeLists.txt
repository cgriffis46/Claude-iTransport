# ST's own WiFi_HTTP_Server (STM32CubeL4, B-L475E-IOT01A) built unchanged,
# with every command to the ISM43362 and every answer traced on USART1 (the
# ST-LINK's virtual COM port, 115200 8N1). The reference to compare our
# eswifi::Ism43362 with on the same board. See README.md.
#
# ST's files come from the STM32CubeL4 package (none are copied here):
#   cmake -S . -B build [-DSTM32CUBE_L4_DIR=<STM32Cube_FW_L4_V1.x.y>] [-G "Unix Makefiles"]
#   cmake --build build      -> build/st_wifi_http_trace.bin
# The network: the bring-up's Core/Inc/wifi_secrets.h, or -DWIFI_SSID=... -DWIFI_PASS=...
cmake_minimum_required(VERSION 3.20)
if(NOT CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/../b_l475e_iot01a_bringup/cmake/arm-none-eabi.cmake")
endif()
project(st_wifi_http_trace C ASM)

set(WIFI_SSID "" CACHE STRING "Wi-Fi network to join (else the bring-up's Core/Inc/wifi_secrets.h)")
set(WIFI_PASS "" CACHE STRING "Its passphrase")
set(TRACE_DATA_BYTES "48" CACHE STRING "Bytes of data shown for R0 answers and S3 sends (0: none)")

# --- the STM32CubeL4 package (the newest in ~/STM32Cube/Repository unless given) ---
set(STM32CUBE_L4_DIR "" CACHE PATH "STM32CubeL4 firmware package (STM32Cube_FW_L4_V1.x.y)")
set(_l4 "${STM32CUBE_L4_DIR}")
if(_l4 STREQUAL "")
    set(_found "")
    foreach(_home "$ENV{HOME}" "$ENV{USERPROFILE}")
        if(NOT _home STREQUAL "")
            file(TO_CMAKE_PATH "${_home}" _home)
            file(GLOB _pkgs LIST_DIRECTORIES true "${_home}/STM32Cube/Repository/STM32Cube_FW_L4_V*")
            foreach(_p ${_pkgs})
                if(EXISTS "${_p}/Projects/B-L475E-IOT01A/Applications/WiFi/WiFi_HTTP_Server/Src/main.c")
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
# Each part can be given on its own (a git clone of STM32CubeL4 keeps the
# HAL, CMSIS device files and BSP in submodules).
foreach(_v STM32_HAL_DIR STM32_CMSIS_DIR STM32_DEVICE_DIR ST_BSP_DIR ST_WIFI_APPS_DIR)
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
if(ST_BSP_DIR STREQUAL "")
    set(ST_BSP_DIR "${_l4}/Drivers/BSP")
endif()
if(ST_WIFI_APPS_DIR STREQUAL "")
    set(ST_WIFI_APPS_DIR "${_l4}/Projects/B-L475E-IOT01A/Applications/WiFi")
endif()
set(APP "${ST_WIFI_APPS_DIR}/WiFi_HTTP_Server")
set(COMMON "${ST_WIFI_APPS_DIR}/Common")
foreach(_f "${APP}/Src/main.c" "${COMMON}/Src/es_wifi.c" "${STM32_HAL_DIR}/Inc/stm32l4xx_hal.h"
        "${STM32_DEVICE_DIR}/Include/stm32l475xx.h" "${STM32_CMSIS_DIR}/Include/core_cm4.h"
        "${ST_BSP_DIR}/B-L475E-IOT01/stm32l475e_iot01.c" "${ST_BSP_DIR}/Components/hts221/hts221.c")
    if(NOT EXISTS "${_f}")
        message(FATAL_ERROR "Not found: ${_f}\nInstall the STM32Cube MCU Package for STM32L4 (CubeMX or "
            "CubeIDE) or give -DSTM32CUBE_L4_DIR=<path>/STM32Cube_FW_L4_V1.x.y (or each *_DIR)")
    endif()
endforeach()
message(STATUS "ST's WiFi_HTTP_Server: ${APP}")

# --- the network --------------------------------------------------------------------
set(DEFS STM32L475xx USE_HAL_DRIVER "TRACE_DATA_BYTES=${TRACE_DATA_BYTES}")
set(_secrets "${CMAKE_CURRENT_SOURCE_DIR}/../b_l475e_iot01a_bringup/Core/Inc/wifi_secrets.h")
if(NOT WIFI_SSID STREQUAL "")
    list(APPEND DEFS "WIFI_SSID=\"${WIFI_SSID}\"" "WIFI_PASS=\"${WIFI_PASS}\"")
elseif(EXISTS "${_secrets}")
    list(APPEND DEFS "WIFI_SECRETS_FILE=\"${_secrets}\"")
else()
    message(FATAL_ERROR "No network: give -DWIFI_SSID=... -DWIFI_PASS=... or write "
        "../b_l475e_iot01a_bringup/Core/Inc/wifi_secrets.h (from its .example)")
endif()

# --- ST's sources, unchanged (their warnings not ours) -------------------------------
file(GLOB HAL_SOURCES "${STM32_HAL_DIR}/Src/stm32l4xx_hal*.c")
list(FILTER HAL_SOURCES EXCLUDE REGEX "template")
set(BSP "${ST_BSP_DIR}/B-L475E-IOT01")
set(ST_SOURCES
    "${APP}/Src/main.c" "${APP}/Src/stm32l4xx_it.c" "${APP}/Src/system_stm32l4xx.c"
    "${APP}/STM32CubeIDE/Application/Startup/startup_stm32l475vgtx.s"
    "${APP}/STM32CubeIDE/Application/User/syscalls.c" "${APP}/STM32CubeIDE/Application/User/sysmem.c"
    "${COMMON}/Src/es_wifi.c" "${COMMON}/Src/es_wifi_io.c" "${COMMON}/Src/wifi.c"
    "${BSP}/stm32l475e_iot01.c" "${BSP}/stm32l475e_iot01_tsensor.c" "${BSP}/stm32l475e_iot01_hsensor.c"
    "${BSP}/stm32l475e_iot01_psensor.c" "${BSP}/stm32l475e_iot01_accelero.c" "${BSP}/stm32l475e_iot01_gyro.c"
    "${BSP}/stm32l475e_iot01_magneto.c"
    "${ST_BSP_DIR}/Components/hts221/hts221.c" "${ST_BSP_DIR}/Components/lps22hb/lps22hb.c"
    "${ST_BSP_DIR}/Components/lsm6dsl/lsm6dsl.c" "${ST_BSP_DIR}/Components/lis3mdl/lis3mdl.c"
    ${HAL_SOURCES})
set_source_files_properties(${ST_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")

set(CPU_FLAGS -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard)
add_executable(st_wifi_http_trace ${ST_SOURCES} trace.c)
set_target_properties(st_wifi_http_trace PROPERTIES SUFFIX ".elf")
target_include_directories(st_wifi_http_trace PRIVATE
    "${APP}/Inc" "${COMMON}/Inc" "${BSP}" "${ST_BSP_DIR}/Components/Common"
    "${STM32_HAL_DIR}/Inc" "${STM32_DEVICE_DIR}/Include" "${STM32_CMSIS_DIR}/Include")
target_compile_definitions(st_wifi_http_trace PRIVATE ${DEFS})
target_compile_options(st_wifi_http_trace PRIVATE ${CPU_FLAGS} -Os -g -ffunction-sections -fdata-sections
    $<$<COMPILE_LANGUAGE:C>:-std=gnu11>)
set_source_files_properties(trace.c PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra")
# The trace sits between ST's code and its own: the module's I/O (wifi.c
# registers these with es_wifi.c), printf's characters (syscalls.c's _write),
# and the join (main.c's SSID/PASSWORD are placeholders).
target_link_options(st_wifi_http_trace PRIVATE ${CPU_FLAGS}
    -T "${APP}/STM32CubeIDE/STM32L475VGTX_FLASH.ld"
    --specs=nano.specs -Wl,--gc-sections -Wl,-Map=st_wifi_http_trace.map -Wl,--print-memory-usage
    -Wl,--wrap=SPI_WIFI_SendData -Wl,--wrap=SPI_WIFI_ReceiveData -Wl,--wrap=__io_putchar
    -Wl,--wrap=WIFI_Connect)

add_custom_command(TARGET st_wifi_http_trace POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary st_wifi_http_trace.elf st_wifi_http_trace.bin
    COMMAND ${CMAKE_OBJCOPY} -O ihex st_wifi_http_trace.elf st_wifi_http_trace.hex
    COMMAND ${CMAKE_SIZE} st_wifi_http_trace.elf)
