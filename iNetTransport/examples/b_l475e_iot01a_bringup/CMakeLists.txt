# b_l475e_iot01a_bringup: the B-L475E-IOT01A's QSPI flash (the MX25R6435F,
# QspiNorFlash on Stm32QspiBus, LittleFS on it with LITTLEFS_DIR) and Wi-Fi
# (the Inventek ISM43362 on SPI3) brought up on FreeRTOS with iNetTransport's
# eswifi::Ism43362 and xWifi: join, DHCP, DNS, the echo service for
# tools/net_bringup.py; the board's HTS221 and LPS22HB on I2C2, the RTC set
# from an HTTP Date header, and with LITTLEFS_DIR and the web HMI a data log
# in CSV files on the flash. See README.md.
#
#   cmake -S . -B build -G "Unix Makefiles"     (or -G Ninja; not Visual Studio)
#   cmake --build build
#   -> build/b_l475e_iot01a_bringup.bin (drag it onto the board's DIS_L4IOT drive), .elf, .hex, .map
#
# With -DMBEDTLS_DIR=<mbedTLS 3.6 source> it also builds b_l475e_iot01a_aws:
# the same steps, then AWS IoT Core over MQTT on mutual TLS instead of the
# echo service (Core/Src/aws.cpp; the thing in Core/Inc/aws_secrets.h).
#
# Options:
#   -DWIFI_SSID=... -DWIFI_PASS=...  the network (or Core/Inc/wifi_secrets.h)
#   -DWIFI_SPI_PRESCALER=SPI_BAUDRATEPRESCALER_32   SPI3 slower (default /8, 10 MHz)
#   -DWIFI_WAKE_HIGH=ON              WAKEUP (PB13) high, as Zephyr drives it (default low, ST's)
#   -DWEB_HMI=OFF                    no web HMI (default on, not in the AWS build: the HMI page of
#                                    hmi/bringup.json on port 80, from LittleFS with LITTLEFS_DIR;
#                                    needs Python 3 at build time for iDisplay's hmi_gen.py)
#   -DTERMINAL_SHELL=OFF             no console (default on with LITTLEFS_DIR and WEB_HMI: xShell on
#                                    USART1, logins from /etc/users, Wi-Fi set up with "wifi setup")
#   -DLITTLEFS_DIR=...               LittleFS 2.9 (git clone --branch v2.9.3
#                                    https://github.com/littlefs-project/littlefs): the file system
#                                    on the QSPI flash (without it: the flash only)
#   -DMBEDTLS_DIR=...                mbedTLS 3.6 (git clone --branch mbedtls-3.6.2
#                                    https://github.com/Mbed-TLS/mbedtls): the AWS build too
#   -DPLC_RETAIN=ON                  retained PLC tags (PLCTransport's PlcTagRegistry, PlcRetainSaver;
#                                    Core/Src/retain.cpp), restored at each start; needs PLCTRANSPORT_DIR
#   -DPLCTRANSPORT_DIR=...           a PLCTransport clone (default ../../../../PLCTransport, next to
#                                    this repository's clone)
#   -DPLC_RETAIN_STORE=LITTLEFS|FRAM where: /plc/retain.bin on LittleFS on the QSPI flash (needs
#                                    LITTLEFS_DIR; the default) or an SPI FRAM on the Arduino header
#                                    (SPI1: D13 SCK, D12 MISO, D11 MOSI, D10 CS)
#   -DSTM32CUBE_L4_DIR=...           the STM32Cube_FW_L4_V1.x.y folder (default: the newest in
#                                    ~/STM32Cube/Repository), or its parts one by one:
#   -DSTM32_HAL_DIR=...              stm32l4xx_hal_driver (Inc/, Src/)
#   -DSTM32_CMSIS_DIR=...            CMSIS (Include/ with core_cm4.h; RTOS2/Include with cmsis_os2.h)
#   -DSTM32_DEVICE_DIR=...           cmsis_device_l4 (Include/, Source/Templates/)
#   -DFREERTOS_DIR=...               FreeRTOS's Source/ (the package's Middlewares/Third_Party/FreeRTOS/Source,
#                                    or ST's stm32_mw_freertos), with CMSIS_RTOS_V2/
#   -DCMSIS_RTOS2_INCLUDE_DIR=...    where cmsis_os2.h is, if neither in CMSIS_RTOS_V2/ nor under
#                                    STM32_CMSIS_DIR (a newer stm32_mw_freertos wants CMSIS 6's)
#
# The GNU Arm toolchain (arm-none-eabi-gcc) must be on PATH.
cmake_minimum_required(VERSION 3.20)

if(NOT CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/arm-none-eabi.cmake")
endif()

project(b_l475e_iot01a_bringup C CXX ASM)

set(WIFI_SSID "" CACHE STRING "Wi-Fi network to join (or Core/Inc/wifi_secrets.h)")
set(WIFI_PASS "" CACHE STRING "Its passphrase")
set(WIFI_SPI_PRESCALER "" CACHE STRING "SPI3 prescaler, e.g. SPI_BAUDRATEPRESCALER_32 (empty: config.h's /8, 10 MHz)")
option(WIFI_WAKE_HIGH "WAKEUP (PB13) high while running, as Zephyr (default low, as ST)" OFF)
set(MBEDTLS_DIR "" CACHE PATH "mbedTLS 3.6 source tree: builds b_l475e_iot01a_aws as well")
set(LITTLEFS_DIR "" CACHE PATH "LittleFS 2.9 source tree: LittleFS on the QSPI flash")
option(WEB_HMI "The web HMI on port 80 (the HMI page, from LittleFS with LITTLEFS_DIR)" ON)
option(TERMINAL_SHELL "Logins and Wi-Fi set-up on the ST-LINK's serial port (needs LITTLEFS_DIR and WEB_HMI)" ON)
option(PLC_RETAIN "Retained PLC tags (PLCTransport), restored at each start" OFF)
set(PLCTRANSPORT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../PLCTransport" CACHE PATH "A PLCTransport clone, for PLC_RETAIN")
set(PLC_RETAIN_STORE "LITTLEFS" CACHE STRING "Where retained tags live: LITTLEFS (the QSPI flash) or FRAM (SPI1)")
set_property(CACHE PLC_RETAIN_STORE PROPERTY STRINGS LITTLEFS FRAM)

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
foreach(_v STM32_HAL_DIR STM32_CMSIS_DIR STM32_DEVICE_DIR FREERTOS_DIR CMSIS_RTOS2_INCLUDE_DIR)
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
if(FREERTOS_DIR STREQUAL "")
    set(FREERTOS_DIR "${_l4}/Middlewares/Third_Party/FreeRTOS/Source")
endif()
if(CMSIS_RTOS2_INCLUDE_DIR STREQUAL "")
    # ST's FreeRTOS middleware carries its own cmsis_os2.h next to cmsis_os2.c
    # (V10.3.1, the STM32CubeL4 package's); newer ones expect CMSIS's.
    if(EXISTS "${FREERTOS_DIR}/CMSIS_RTOS_V2/cmsis_os2.h")
        set(CMSIS_RTOS2_INCLUDE_DIR "${FREERTOS_DIR}/CMSIS_RTOS_V2")
    else()
        set(CMSIS_RTOS2_INCLUDE_DIR "${STM32_CMSIS_DIR}/RTOS2/Include")
    endif()
endif()
if(NOT EXISTS "${STM32_HAL_DIR}/Inc/stm32l4xx_hal.h")
    message(FATAL_ERROR "STM32L4 HAL not found at \"${STM32_HAL_DIR}\": install the STM32Cube MCU Package "
        "for STM32L4 (CubeMX or CubeIDE) or give -DSTM32CUBE_L4_DIR=<path>/STM32Cube_FW_L4_V1.18.x")
endif()
if(NOT EXISTS "${FREERTOS_DIR}/tasks.c" OR NOT EXISTS "${FREERTOS_DIR}/CMSIS_RTOS_V2/cmsis_os2.c")
    message(FATAL_ERROR "FreeRTOS (with CMSIS_RTOS_V2/) not found at \"${FREERTOS_DIR}\" (the package's "
        "Middlewares/Third_Party/FreeRTOS/Source): give -DFREERTOS_DIR")
endif()
if(NOT EXISTS "${CMSIS_RTOS2_INCLUDE_DIR}/cmsis_os2.h")
    message(FATAL_ERROR "cmsis_os2.h not found in \"${CMSIS_RTOS2_INCLUDE_DIR}\": give -DCMSIS_RTOS2_INCLUDE_DIR "
        "(CMSIS's RTOS2/Include)")
endif()
message(STATUS "STM32L4 HAL: ${STM32_HAL_DIR}")
message(STATUS "FreeRTOS: ${FREERTOS_DIR}")

set(REPO "${CMAKE_CURRENT_SOURCE_DIR}/../../..")
set(IT "${REPO}/iTransport/itransport")
set(INET "${REPO}/iNetTransport")
# services.cpp/.h (the echo service and its client threads) are the L432
# bring-up's, used as they are. Its Core/Inc comes after this project's, so
# the main.h, config.h, log.h and FreeRTOSConfig.h found are these.
set(L432 "${INET}/examples/stm32l432kc_atwin1500c_bringup")

set(CPU_FLAGS -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard)
set(DEFS USE_HAL_DRIVER STM32L475xx ITRANSPORT_DEBUG=0 WIFI_WAKE_HIGH=$<BOOL:${WIFI_WAKE_HIGH}>)
if(NOT WIFI_SSID STREQUAL "")
    list(APPEND DEFS "WIFI_SSID=\"${WIFI_SSID}\"" "WIFI_PASS=\"${WIFI_PASS}\"")
endif()
if(NOT WIFI_SPI_PRESCALER STREQUAL "")
    list(APPEND DEFS WIFI_SPI_PRESCALER=${WIFI_SPI_PRESCALER})
endif()
# The QSPI flash, and LittleFS on it when LITTLEFS_DIR is given (both builds).
set(FLASH_SOURCES
    Core/Src/flash.cpp
    Core/Src/wifisetup.cpp     # the network from /etc/wifi (the compiled one without LittleFS)
    "${INET}/hw/stm32/src/Stm32QspiBus.cpp"
    "${INET}/hw/stm32/src/Stm32QspiItCallbacks.cpp"   # the HAL's weak QSPI callbacks: compiled here
    "${INET}/storage/src/QspiNorFlash.cpp")
set(FLASH_INCS "${INET}/storage/inc" "${REPO}/iDisplay/terminal/inc")   # iWifiSetup.h (wifisetup.h)
if(NOT LITTLEFS_DIR STREQUAL "")
    if(NOT EXISTS "${LITTLEFS_DIR}/lfs.c")
        message(FATAL_ERROR "LittleFS not found at \"${LITTLEFS_DIR}\" (a littlefs source tree)")
    endif()
    message(STATUS "LittleFS: ${LITTLEFS_DIR}")
    list(APPEND FLASH_SOURCES "${INET}/storage/src/LittleFsNor.cpp" "${INET}/storage/src/LittleFsBlob.cpp"
        "${LITTLEFS_DIR}/lfs.c" "${LITTLEFS_DIR}/lfs_util.c")
    list(APPEND FLASH_INCS "${LITTLEFS_DIR}")
    list(APPEND DEFS BRINGUP_LITTLEFS=1 LFS_NO_MALLOC)
    set_source_files_properties("${LITTLEFS_DIR}/lfs.c" "${LITTLEFS_DIR}/lfs_util.c" PROPERTIES COMPILE_OPTIONS "-w")
endif()

# The sensors (HTS221, LPS22HB on I2C2) and the time (the RTC, set from an
# HTTP Date header by xHttpClient), in both builds.
set(ISENSOR "${REPO}/isensor")
set(TIME_SENSOR_SOURCES
    Core/Src/clock.cpp
    Core/Src/sensors.cpp
    "${IT}/src/I2CTransport.cpp"
    "${IT}/hw/stm32/src/Stm32HalI2CTransport.cpp"
    "${IT}/hw/stm32/src/Stm32I2CItCallbacks.cpp"   # the HAL's weak I2C callbacks: compiled here
    "${INET}/hw/freertos/src/xHttpClient.cpp"
    "${INET}/http/src/HttpClientProtocol.cpp"
    "${INET}/http/src/HttpLexer.cpp"
    "${INET}/http/src/HttpDate.cpp"
    Core/Src/datalog.cpp                    # empty without BRINGUP_LOG
    "${INET}/storage/src/CsvDayLog.cpp")    # its formatNumber() for the log's numbers in any case
set(TIME_SENSOR_INCS "${INET}/http/inc" "${IT}/hw/freertos/inc"
    "${ISENSOR}/inc" "${ISENSOR}/hts221/inc" "${ISENSOR}/lps35hw/inc")

# The web HMI: iDisplay's hmi_gen.py makes the HMI page of hmi/bringup.json,
# tools/embed_pages.py turns it (and a gzipped copy) into web_pages.cpp; then
# xHttpServer, the HTTP code, HttpLittleFsFiles and iDisplay's tag table and
# tag JSON.
set(WEB_SOURCES "")
set(WEB_INCS "")
set(LOG_DEFS "")
if(WEB_HMI)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(IDISPLAY "${REPO}/iDisplay")
    set(HMI_OUT "${CMAKE_CURRENT_BINARY_DIR}/hmi_bringup")
    add_custom_command(OUTPUT "${HMI_OUT}/bringup_preview.html" "${HMI_OUT}/bringup_hmi.cpp" "${HMI_OUT}/bringup_hmi.h"
        COMMAND Python3::Interpreter "${IDISPLAY}/hmi/tools/hmi_gen.py" "${CMAKE_CURRENT_SOURCE_DIR}/hmi/bringup.json"
                --out-dir "${HMI_OUT}" --force
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/hmi/bringup.json" "${IDISPLAY}/hmi/tools/hmi_gen.py"
                "${IDISPLAY}/hmi/tools/hmi_render.js" "${IDISPLAY}/hmi/tools/preview_template.html"
                "${IDISPLAY}/src/Font5x7.cpp"
        COMMENT "hmi_gen.py bringup"
        VERBATIM)
    add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/web_pages.cpp"
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_pages.py"
                "${CMAKE_CURRENT_BINARY_DIR}/web_pages.cpp" "/hmi.html=${HMI_OUT}/bringup_preview.html" --gzip
        DEPENDS "${HMI_OUT}/bringup_preview.html" "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_pages.py"
        COMMENT "embed_pages.py: the HMI page into the firmware"
        VERBATIM)
    set(WEB_SOURCES
        Core/Src/web.cpp
        "${CMAKE_CURRENT_BINARY_DIR}/web_pages.cpp"
        "${INET}/hw/freertos/src/xHttpServer.cpp"
        "${INET}/http/src/HttpRequest.cpp"
        "${INET}/http/src/HttpResponse.cpp"
        "${INET}/http/src/HttpConnection.cpp"
        "${INET}/http/src/HttpFiles.cpp"
        "${IDISPLAY}/hmi/src/xTagTable.cpp"
        "${IDISPLAY}/hmi/src/xTagJson.cpp"
        "${IDISPLAY}/hmi/src/xHmi.cpp")   # formatNumber() (the rest is gc'd away)
    if(NOT LITTLEFS_DIR STREQUAL "")
        # The data log on the same files (datalog.cpp): its CSV files listed
        # and downloaded by the web server.
        list(APPEND WEB_SOURCES "${INET}/storage/src/HttpLittleFsFiles.cpp")
        set(LOG_DEFS BRINGUP_LOG=1)
    endif()
    set(WEB_INCS "${INET}/http/inc" "${IDISPLAY}/hmi/inc" "${IDISPLAY}/gui/inc" "${IDISPLAY}/inc")
    # The console: xShell on USART1 with iAuth's logins (/etc/users) and the
    # Wi-Fi set-up (/etc/wifi), the panel's HMI tables for its tags.
    if(TERMINAL_SHELL AND NOT LITTLEFS_DIR STREQUAL "")
        set(IAUTH "${REPO}/iAuth")
        file(GLOB IAUTH_SOURCES "${IAUTH}/src/*.cpp")
        list(APPEND WEB_SOURCES
            Core/Src/console.cpp
            "${HMI_OUT}/bringup_hmi.cpp"
            "${IT}/hw/stm32/src/Stm32HalUartTransport.cpp"
            "${IT}/hw/stm32/src/Stm32UartItCallbacks.cpp"   # the HAL's weak UART callbacks: compiled here
            "${IDISPLAY}/terminal/src/xShell.cpp"
            "${IDISPLAY}/terminal/src/xShellAuth.cpp"
            "${IDISPLAY}/terminal/src/xShellWifi.cpp"
            "${IDISPLAY}/terminal/src/xLogLines.cpp"
            "${IDISPLAY}/src/iTextSurface.cpp"              # xHmi draws (the shell's panel)
            "${IDISPLAY}/gui/src/xTime.cpp"
            "${IT}/src/OneWireUartTransport.cpp"            # named by the UART callbacks
            ${IAUTH_SOURCES})
        list(APPEND WEB_INCS "${HMI_OUT}" "${IDISPLAY}/terminal/inc" "${IAUTH}/inc" "${REPO}/iRadio/crypto/inc")
        list(APPEND LOG_DEFS BRINGUP_SHELL=1)
    endif()
endif()

# Retained PLC tags: PLCTransport's registry and saver, on LittleFS or an SPI FRAM.
set(RETAIN_SOURCES "")
set(RETAIN_INCS "")
set(RETAIN_DEFS "")
if(PLC_RETAIN)
    if(NOT EXISTS "${PLCTRANSPORT_DIR}/inc/PlcRetainSaver.h")
        message(FATAL_ERROR "PLC_RETAIN: no PLCTransport with PlcRetainSaver.h at \"${PLCTRANSPORT_DIR}\": give -DPLCTRANSPORT_DIR")
    endif()
    # cxx_support.cpp: operator new on FreeRTOS's heap (the registry allocates while tags are
    # registered), and libstdc++'s __throw_*() as panics, so newlib's abort() stays out
    set(RETAIN_SOURCES Core/Src/retain.cpp Core/Src/cxx_support.cpp "${PLCTRANSPORT_DIR}/src/PlcRetainCodec.cpp")
    set(RETAIN_INCS "${PLCTRANSPORT_DIR}/inc")
    # PlcTagRegistry's lock: a CMSIS-RTOS2 mutex (the toolchain has no std::mutex).
    set(RETAIN_DEFS BRINGUP_RETAIN=1 PLC_MUTEX_USE_CMSIS_RTOS2)
    if(PLC_RETAIN_STORE STREQUAL "FRAM")
        list(APPEND RETAIN_SOURCES
            "${INET}/storage/src/SpiFram.cpp"
            "${INET}/storage/src/NvRamBlobStore.cpp"
            "${IT}/src/SpiBlockTransport.cpp"
            "${IT}/hw/stm32/src/Stm32HalSpiBlockTransport.cpp")
        list(APPEND RETAIN_INCS "${IT}/hw/freertos/inc")
        list(APPEND RETAIN_DEFS BRINGUP_RETAIN_FRAM=1)
        message(STATUS "Retained PLC tags: on an SPI FRAM (SPI1, the Arduino header)")
    elseif(PLC_RETAIN_STORE STREQUAL "LITTLEFS")
        if(LITTLEFS_DIR STREQUAL "")
            message(FATAL_ERROR "PLC_RETAIN_STORE=LITTLEFS needs LITTLEFS_DIR (or use FRAM)")
        endif()
        list(APPEND RETAIN_SOURCES "${INET}/storage/src/LittleFsBlobStore.cpp")
        list(APPEND RETAIN_DEFS BRINGUP_RETAIN_FRAM=0)
        message(STATUS "Retained PLC tags: on LittleFS (/plc/retain.bin)")
    else()
        message(FATAL_ERROR "PLC_RETAIN_STORE: LITTLEFS or FRAM, not \"${PLC_RETAIN_STORE}\"")
    endif()
endif()

set(INCS
    "${CMAKE_CURRENT_SOURCE_DIR}/Core/Inc"
    "${STM32_HAL_DIR}/Inc"
    "${STM32_DEVICE_DIR}/Include"
    "${STM32_CMSIS_DIR}/Include"
    "${CMSIS_RTOS2_INCLUDE_DIR}"
    "${FREERTOS_DIR}/include"
    "${FREERTOS_DIR}/portable/GCC/ARM_CM4F"
    "${FREERTOS_DIR}/CMSIS_RTOS_V2")

# --- ST's HAL, CMSIS and FreeRTOS, built as they come --------------------------------
set(HAL_MODULES hal hal_cortex hal_dma hal_dma_ex hal_exti hal_flash hal_flash_ex hal_flash_ramfunc
                hal_gpio hal_i2c hal_i2c_ex hal_pwr hal_pwr_ex hal_qspi hal_rcc hal_rcc_ex hal_rng hal_rtc hal_rtc_ex
                hal_spi hal_spi_ex hal_uart hal_uart_ex)
set(VENDOR_SOURCES
    "${STM32_DEVICE_DIR}/Source/Templates/system_stm32l4xx.c"
    "${STM32_DEVICE_DIR}/Source/Templates/gcc/startup_stm32l475xx.s"
    "${FREERTOS_DIR}/tasks.c"
    "${FREERTOS_DIR}/queue.c"
    "${FREERTOS_DIR}/list.c"
    "${FREERTOS_DIR}/timers.c"
    "${FREERTOS_DIR}/event_groups.c"
    "${FREERTOS_DIR}/stream_buffer.c"
    "${FREERTOS_DIR}/portable/GCC/ARM_CM4F/port.c"
    "${FREERTOS_DIR}/CMSIS_RTOS_V2/cmsis_os2.c")
foreach(_m ${HAL_MODULES})
    list(APPEND VENDOR_SOURCES "${STM32_HAL_DIR}/Src/stm32l4xx_${_m}.c")
endforeach()
add_library(bringup_vendor OBJECT ${VENDOR_SOURCES})
target_include_directories(bringup_vendor PRIVATE ${INCS})
target_compile_definitions(bringup_vendor PRIVATE ${DEFS})
target_compile_options(bringup_vendor PRIVATE ${CPU_FLAGS} -Os -g -ffunction-sections -fdata-sections -w
    $<$<COMPILE_LANGUAGE:ASM>:-x assembler-with-cpp>)

# --- this repository and the firmware: C++14 as STM32CubeIDE builds it, warnings on ----
add_executable(b_l475e_iot01a_bringup
    Core/Src/main.cpp
    Core/Src/board.cpp
    Core/Src/it.cpp
    Core/Src/log.cpp
    Core/Src/bringup.cpp
    Core/Src/syscalls.c
    Core/Src/sysmem.c
    "${L432}/Core/Src/services.cpp"
    "${IT}/src/BusTransport.cpp"
    "${IT}/hw/stm32/src/Stm32SpiItCallbacks.cpp"   # the HAL's weak SPI callbacks: compiled here, never archived
    "${INET}/hw/stm32/src/Stm32EsWifiSpiBus.cpp"
    "${INET}/ism43362/src/Ism43362.cpp"
    "${INET}/hw/freertos/src/xNetInterface.cpp"
    "${INET}/hw/freertos/src/xClient.cpp"
    "${INET}/hw/freertos/src/xWifi.cpp"
    ${FLASH_SOURCES}
    ${TIME_SENSOR_SOURCES}
    ${WEB_SOURCES}
    ${RETAIN_SOURCES}
    "${FREERTOS_DIR}/portable/MemMang/heap_4.c"   # per firmware: configTOTAL_HEAP_SIZE differs
    $<TARGET_OBJECTS:bringup_vendor>)
set_source_files_properties("${FREERTOS_DIR}/portable/MemMang/heap_4.c" PROPERTIES COMPILE_OPTIONS "-w")
set_target_properties(b_l475e_iot01a_bringup PROPERTIES SUFFIX ".elf" CXX_STANDARD 14 CXX_EXTENSIONS ON)
target_include_directories(b_l475e_iot01a_bringup PRIVATE ${INCS}
    "${IT}/inc" "${IT}/hw/stm32/inc"
    "${INET}/inc" "${INET}/hw/freertos/inc" "${INET}/hw/stm32/inc" "${INET}/ism43362/inc" ${FLASH_INCS} ${TIME_SENSOR_INCS} ${WEB_INCS}
    ${RETAIN_INCS} "${L432}/Core/Inc")
target_compile_definitions(b_l475e_iot01a_bringup PRIVATE ${DEFS} BRINGUP_WEB=$<BOOL:${WEB_HMI}> ${LOG_DEFS} ${RETAIN_DEFS})
target_compile_options(b_l475e_iot01a_bringup PRIVATE ${CPU_FLAGS} -Os -g -ffunction-sections -fdata-sections
    -Wall -Wextra $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit>)
target_link_options(b_l475e_iot01a_bringup PRIVATE ${CPU_FLAGS} -T "${CMAKE_CURRENT_SOURCE_DIR}/STM32L475VGTX_FLASH.ld"
    --specs=nano.specs --specs=nosys.specs -Wl,--gc-sections -Wl,-Map=b_l475e_iot01a_bringup.map
    -Wl,--print-memory-usage)

add_custom_command(TARGET b_l475e_iot01a_bringup POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary b_l475e_iot01a_bringup.elf b_l475e_iot01a_bringup.bin
    COMMAND ${CMAKE_OBJCOPY} -O ihex b_l475e_iot01a_bringup.elf b_l475e_iot01a_bringup.hex
    COMMAND ${CMAKE_SIZE} b_l475e_iot01a_bringup.elf)

# --- the AWS build: the same steps, then AWS IoT Core on MQTT over mutual TLS ------
if(NOT MBEDTLS_DIR STREQUAL "")
    if(NOT EXISTS "${MBEDTLS_DIR}/include/mbedtls/ssl.h")
        message(FATAL_ERROR "mbedTLS not found at \"${MBEDTLS_DIR}\" (an mbedTLS 3.6 source tree)")
    endif()
    message(STATUS "mbedTLS: ${MBEDTLS_DIR} (the AWS build)")
    # mbedTLS with iNetTransport's configuration; entropy only from the RNG
    # (mbedtls_hardware_poll(), iNetTransport/hw/stm32/src/TlsStm32Rng.cpp).
    set(TLS_DEFS "MBEDTLS_CONFIG_FILE=\"inet_mbedtls_config.h\"" INET_TLS_HARDWARE_RNG)
    set(TLS_INCS "${MBEDTLS_DIR}/include" "${INET}/tls/config")
    file(GLOB MBEDTLS_SOURCES "${MBEDTLS_DIR}/library/*.c")
    add_library(aws_mbedtls OBJECT ${MBEDTLS_SOURCES})
    target_include_directories(aws_mbedtls PRIVATE ${TLS_INCS} "${MBEDTLS_DIR}/library")
    target_compile_definitions(aws_mbedtls PRIVATE ${TLS_DEFS})
    target_compile_options(aws_mbedtls PRIVATE ${CPU_FLAGS} -Os -g -ffunction-sections -fdata-sections -w)

    add_executable(b_l475e_iot01a_aws
        Core/Src/main.cpp
        Core/Src/board.cpp
        Core/Src/it.cpp
        Core/Src/log.cpp
        Core/Src/bringup.cpp
        Core/Src/aws.cpp
        Core/Src/syscalls.c
        Core/Src/sysmem.c
        "${IT}/src/BusTransport.cpp"
        "${IT}/hw/stm32/src/Stm32SpiItCallbacks.cpp"
        "${INET}/hw/stm32/src/Stm32EsWifiSpiBus.cpp"
        "${INET}/hw/stm32/src/TlsStm32Rng.cpp"
        "${INET}/ism43362/src/Ism43362.cpp"
        "${INET}/hw/freertos/src/xNetInterface.cpp"
        "${INET}/hw/freertos/src/xClient.cpp"
        "${INET}/hw/freertos/src/xWifi.cpp"
        "${INET}/hw/freertos/src/xMqttClient.cpp"
        "${INET}/mqtt/src/MqttClient.cpp"
        "${INET}/tls/src/MbedTlsClient.cpp"
        ${FLASH_SOURCES}
        ${TIME_SENSOR_SOURCES}
        "${FREERTOS_DIR}/portable/MemMang/heap_4.c"
        $<TARGET_OBJECTS:bringup_vendor>
        $<TARGET_OBJECTS:aws_mbedtls>)
    set_target_properties(b_l475e_iot01a_aws PROPERTIES SUFFIX ".elf" CXX_STANDARD 14 CXX_EXTENSIONS ON)
    target_include_directories(b_l475e_iot01a_aws PRIVATE ${INCS}
        "${IT}/inc" "${IT}/hw/stm32/inc"
        "${INET}/inc" "${INET}/hw/freertos/inc" "${INET}/hw/stm32/inc" "${INET}/ism43362/inc"
        "${INET}/mqtt/inc" "${INET}/tls/inc" ${TLS_INCS} ${FLASH_INCS} ${TIME_SENSOR_INCS}
        "${L432}/Core/Inc")
    target_compile_definitions(b_l475e_iot01a_aws PRIVATE ${DEFS} ${TLS_DEFS} BRINGUP_AWS=1)
    target_compile_options(b_l475e_iot01a_aws PRIVATE ${CPU_FLAGS} -Os -g -ffunction-sections -fdata-sections
        -Wall -Wextra $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit>)
    target_link_options(b_l475e_iot01a_aws PRIVATE ${CPU_FLAGS} -T "${CMAKE_CURRENT_SOURCE_DIR}/STM32L475VGTX_FLASH.ld"
        --specs=nano.specs --specs=nosys.specs -Wl,--gc-sections -Wl,-Map=b_l475e_iot01a_aws.map
        -Wl,--print-memory-usage)
    add_custom_command(TARGET b_l475e_iot01a_aws POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary b_l475e_iot01a_aws.elf b_l475e_iot01a_aws.bin
        COMMAND ${CMAKE_OBJCOPY} -O ihex b_l475e_iot01a_aws.elf b_l475e_iot01a_aws.hex
        COMMAND ${CMAKE_SIZE} b_l475e_iot01a_aws.elf)
endif()
