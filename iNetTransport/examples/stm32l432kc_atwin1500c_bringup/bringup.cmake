# The bring-up firmware's build, shared by this CubeIDE project's
# CMakeLists.txt and the command-line one in ../stm32l432kc_bringup. Include
# it after project(), with these set:
#   BRINGUP_TARGET          the executable's name (".elf" is added)
#   BRINGUP_LINKER_SCRIPT   the linker script, a full path
#   and option(BRINGUP_ETH/WIFI/WINC ...) declared with the project's
#   defaults, exactly one ON (the option() calls here then change nothing)
#
# ST's HAL, CMSIS and FreeRTOS come from the STM32CubeL4 package, which
# CubeIDE and CubeMX download to ~/STM32Cube/Repository/STM32Cube_FW_L4_V1.x.y
# (%USERPROFILE% on Windows). The newest one there is used unless
# STM32CUBE_L4_DIR names one; its folders can also be given one by one
# (STM32_HAL_DIR, STM32_CMSIS_DIR, STM32_DEVICE_DIR, FREERTOS_DIR,
# FREERTOS_RTOS2_DIR) when they don't follow the package layout.
#
# The startup file and system_stm32l4xx.c come from the package too: the
# vector names in CubeIDE's empty-project startup (DMA1_CH2_IRQHandler,
# TIM6_DACUNDER_IRQHandler) aren't the ones the HAL's and this firmware's
# handlers use, and a handler with the wrong name builds silently and is
# never called.

set(BRINGUP_DIR ${CMAKE_CURRENT_LIST_DIR})

# --- the STM32CubeL4 package --------------------------------------------
set(STM32CUBE_L4_DIR "" CACHE PATH "STM32CubeL4 firmware package (STM32Cube_FW_L4_V1.x.y); empty: the newest in ~/STM32Cube/Repository")
set(_l4 "${STM32CUBE_L4_DIR}")
if(_l4 STREQUAL "")
    set(_found "")
    set(_seen "")
    foreach(_home "$ENV{HOME}" "$ENV{USERPROFILE}")
        if(NOT _home STREQUAL "")
            file(TO_CMAKE_PATH "${_home}" _home)
            file(GLOB _pkgs LIST_DIRECTORIES true "${_home}/STM32Cube/Repository/STM32Cube_FW_L4_V*")
            list(APPEND _seen ${_pkgs})
            # Only an unpacked package: on Windows the glob ignores case and
            # also matches the zip CubeMX downloaded (stm32cube_fw_l4_v1182.zip),
            # which the version sort would put first.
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
foreach(_v STM32_HAL_DIR STM32_CMSIS_DIR STM32_DEVICE_DIR FREERTOS_DIR FREERTOS_RTOS2_DIR)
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
if(FREERTOS_RTOS2_DIR STREQUAL "")
    set(FREERTOS_RTOS2_DIR "${FREERTOS_DIR}/CMSIS_RTOS_V2")
endif()

if(NOT EXISTS "${STM32_HAL_DIR}/Inc/stm32l4xx_hal.h")
    message(FATAL_ERROR "STM32L4 HAL not found at \"${STM32_HAL_DIR}\".\n"
        "No STM32Cube_FW_L4 package in ~/STM32Cube/Repository: open CubeMX (or CubeIDE's Help > Manage "
        "embedded software packages), install STM32Cube MCU Package for STM32L4 Series, or give its folder: "
        "-DSTM32CUBE_L4_DIR=<path>/STM32Cube_FW_L4_V1.18.2\n"
        "Looked at (a package is a folder with Drivers/STM32L4xx_HAL_Driver in it): ${_seen}")
endif()
if(NOT EXISTS "${FREERTOS_DIR}/tasks.c")
    message(FATAL_ERROR "FreeRTOS not found at \"${FREERTOS_DIR}\" (the package's Middlewares/Third_Party/FreeRTOS/Source).")
endif()
message(STATUS "STM32L4 HAL: ${STM32_HAL_DIR}")

# --- what to bring up: one interface per board ---------------------------
option(BRINGUP_ETH  "W5500 Ethernet on SPI1" OFF)
option(BRINGUP_WIFI "ESP-AT Wi-Fi on USART1" OFF)
option(BRINGUP_WINC "ATWINC1500 Wi-Fi on SPI1" OFF)
option(BRINGUP_HMI  "SSD1306 OLED + LPS35HW on I2C1 (PA9/PA10), with the HMI" OFF)
option(ETH_DHCP     "Ethernet address by DHCP" ON)
set(WIFI_SSID "" CACHE STRING "Wi-Fi network to join (or Core/Inc/wifi_secrets.h)")
set(WIFI_PASS "" CACHE STRING "Its passphrase")
set(ESP_BAUD 115200 CACHE STRING "ESP-AT module's UART baud rate")
set(WINC_SPI_PRESCALER "" CACHE STRING "ATWINC1500 SPI prescaler, e.g. SPI_BAUDRATEPRESCALER_32 (empty: config.h's /8, 10 MHz)")

# One interface per board: the L432 doesn't have the RAM for two and an
# application besides (two: 54 KB of its 64 KB taken before any
# application code; one: about 48.5 KB, heap included).
set(_ifaces 0)
foreach(_o BRINGUP_ETH BRINGUP_WIFI BRINGUP_WINC)
    if(${_o})
        math(EXPR _ifaces "${_ifaces} + 1")
    endif()
endforeach()
if(_ifaces GREATER 1)
    message(FATAL_ERROR "More than one of BRINGUP_ETH, BRINGUP_WIFI and BRINGUP_WINC is ON. An L432 board has "
        "one network interface: for Wi-Fi, use -DBRINGUP_ETH=OFF with -DBRINGUP_WIFI=ON (ESP-AT) or "
        "-DBRINGUP_WINC=ON (ATWINC1500). A board with more needs a bigger STM32.")
endif()
if(BRINGUP_HMI AND BRINGUP_WIFI)
    message(FATAL_ERROR "BRINGUP_HMI puts I2C1 on PA9/PA10, which the ESP-AT module's USART1 uses: "
        "turn one of BRINGUP_HMI and BRINGUP_WIFI off.")
endif()
if(_ifaces EQUAL 0)
    message(FATAL_ERROR "Choose a network interface: -DBRINGUP_ETH=ON (W5500), -DBRINGUP_WIFI=ON (ESP-AT) "
        "or -DBRINGUP_WINC=ON (ATWINC1500).")
endif()

set(REPO "${BRINGUP_DIR}/../../..")
set(IT "${REPO}/iTransport/itransport")
set(INET "${REPO}/iNetTransport")
set(CORE "${BRINGUP_DIR}/Core")
set(ISENSOR "${REPO}/isensor")
set(IDISPLAY "${REPO}/iDisplay")

set(CPU_FLAGS -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard)

# --- ST's HAL, CMSIS and FreeRTOS: built as they come ---------------------
set(HAL_MODULES hal hal_cortex hal_dma hal_dma_ex hal_exti hal_flash hal_flash_ex hal_flash_ramfunc
                hal_gpio hal_i2c hal_i2c_ex hal_pwr hal_pwr_ex hal_rcc hal_rcc_ex hal_spi hal_spi_ex
                hal_uart hal_uart_ex)
set(VENDOR_SOURCES
    "${STM32_DEVICE_DIR}/Source/Templates/system_stm32l4xx.c"
    "${STM32_DEVICE_DIR}/Source/Templates/gcc/startup_stm32l432xx.s"
    "${FREERTOS_DIR}/tasks.c"
    "${FREERTOS_DIR}/queue.c"
    "${FREERTOS_DIR}/list.c"
    "${FREERTOS_DIR}/timers.c"
    "${FREERTOS_DIR}/event_groups.c"
    "${FREERTOS_DIR}/stream_buffer.c"
    "${FREERTOS_DIR}/portable/GCC/ARM_CM4F/port.c"
    "${FREERTOS_DIR}/portable/MemMang/heap_4.c"
    "${FREERTOS_RTOS2_DIR}/cmsis_os2.c"
)
foreach(m ${HAL_MODULES})
    list(APPEND VENDOR_SOURCES "${STM32_HAL_DIR}/Src/stm32l4xx_${m}.c")
endforeach()

set(INCLUDES
    "${CORE}/Inc"
    "${STM32_HAL_DIR}/Inc"
    "${STM32_CMSIS_DIR}/Include"
    "${STM32_DEVICE_DIR}/Include"
    "${STM32_CMSIS_DIR}/RTOS2/Include"
    "${FREERTOS_DIR}/include"
    "${FREERTOS_DIR}/portable/GCC/ARM_CM4F"
    "${FREERTOS_RTOS2_DIR}"
    "${IT}/inc" "${IT}/hw/stm32/inc" "${IT}/hw/freertos/inc"
    "${INET}/inc" "${INET}/hw/freertos/inc" "${INET}/dhcp/inc" "${INET}/dns/inc" "${INET}/sntp/inc"
    "${INET}/w5500/inc" "${INET}/espat/inc" "${INET}/winc1500/inc"
)
if(BRINGUP_HMI)
    list(APPEND INCLUDES
        "${ISENSOR}/inc" "${ISENSOR}/lps35hw/inc"
        "${IDISPLAY}/inc" "${IDISPLAY}/ssd1306/inc" "${IDISPLAY}/gui/inc" "${IDISPLAY}/hmi/inc"
        "${IDISPLAY}/hw/freertos/inc")
endif()

set(DEFS STM32L432xx USE_HAL_DRIVER
    BRINGUP_ETH=$<BOOL:${BRINGUP_ETH}> BRINGUP_WIFI=$<BOOL:${BRINGUP_WIFI}> BRINGUP_WINC=$<BOOL:${BRINGUP_WINC}>
    BRINGUP_HMI=$<BOOL:${BRINGUP_HMI}> ETH_DHCP=$<BOOL:${ETH_DHCP}> ESP_BAUD=${ESP_BAUD})
if(NOT WIFI_SSID STREQUAL "")
    list(APPEND DEFS "WIFI_SSID=\"${WIFI_SSID}\"" "WIFI_PASS=\"${WIFI_PASS}\"")
endif()
if(NOT WINC_SPI_PRESCALER STREQUAL "")
    list(APPEND DEFS WINC_SPI_PRESCALER=${WINC_SPI_PRESCALER})
endif()

# -Os in Debug and Release alike: the thread stacks and the heap were sized
# at -Os (a Release build's -O3 comes before it and loses).
add_library(${BRINGUP_TARGET}_vendor OBJECT ${VENDOR_SOURCES})
target_include_directories(${BRINGUP_TARGET}_vendor PRIVATE ${INCLUDES})
target_compile_definitions(${BRINGUP_TARGET}_vendor PRIVATE ${DEFS})
target_compile_options(${BRINGUP_TARGET}_vendor PRIVATE ${CPU_FLAGS} -Os -g -ffunction-sections -fdata-sections
    $<$<COMPILE_LANGUAGE:ASM>:-x assembler-with-cpp>)

# --- this repository and the firmware: warnings on ------------------------
add_executable(${BRINGUP_TARGET}
    "${CORE}/Src/main.cpp"
    "${CORE}/Src/board.cpp"
    "${CORE}/Src/it.cpp"
    "${CORE}/Src/log.cpp"
    "${CORE}/Src/bringup.cpp"
    "${CORE}/Src/services.cpp"
    "${CORE}/Src/syscalls.c"
    "${CORE}/Src/sysmem.c"
    "${IT}/src/BusTransport.cpp"
    "${IT}/src/SpiBlockTransport.cpp"
    "${IT}/src/OneWireUartTransport.cpp"
    "${IT}/hw/stm32/src/Stm32HalSpiBlockTransport.cpp"
    "${IT}/hw/stm32/src/Stm32SpiItCallbacks.cpp"
    "${IT}/hw/stm32/src/Stm32HalUartTransport.cpp"
    "${IT}/hw/stm32/src/Stm32UartItCallbacks.cpp"
    "${INET}/hw/freertos/src/xNetInterface.cpp"
    "${INET}/hw/freertos/src/xClient.cpp"
    "${INET}/hw/freertos/src/xWifi.cpp"
    "${INET}/dhcp/src/DhcpClient.cpp"
    "${INET}/dns/src/DnsClient.cpp"
    "${INET}/sntp/src/SntpClient.cpp"
    $<TARGET_OBJECTS:${BRINGUP_TARGET}_vendor>
)
if(BRINGUP_HMI)
    target_sources(${BRINGUP_TARGET} PRIVATE
        "${CORE}/Src/hmi.cpp"
        "${IT}/src/I2CTransport.cpp"
        "${IT}/hw/stm32/src/Stm32HalI2CTransport.cpp"
        "${IT}/hw/stm32/src/Stm32I2CItCallbacks.cpp"
        "${IDISPLAY}/src/Font5x7.cpp"
        "${IDISPLAY}/src/MonoCanvas.cpp"
        "${IDISPLAY}/src/iTextSurface.cpp"
        "${IDISPLAY}/gui/src/xGuiCore.cpp"
        "${IDISPLAY}/gui/src/xTime.cpp"
        "${IDISPLAY}/hmi/src/xHmi.cpp"
        "${IDISPLAY}/hmi/src/xTagTable.cpp"
        "${IDISPLAY}/hw/freertos/src/xGui.cpp")
    # The HMI's tables, from hmi/bringup.json by iDisplay's hmi_gen.py. With
    # Python 3 they are made again at build time from the JSON; without it
    # (CubeIDE on a PC with no Python) the copies in hmi/ are used, which
    # hmi_gen.py wrote: run it again by hand after changing the JSON:
    #   python3 iDisplay/hmi/tools/hmi_gen.py <this folder>/hmi/bringup.json --out-dir <this folder>/hmi --no-preview
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        set(_hmi "${CMAKE_CURRENT_BINARY_DIR}/hmi")
        add_custom_command(OUTPUT "${_hmi}/bringup_hmi.h" "${_hmi}/bringup_hmi.cpp"
            COMMAND Python3::Interpreter "${IDISPLAY}/hmi/tools/hmi_gen.py" "${BRINGUP_DIR}/hmi/bringup.json"
                    --out-dir "${_hmi}" --force
            DEPENDS "${BRINGUP_DIR}/hmi/bringup.json" "${IDISPLAY}/hmi/tools/hmi_gen.py"
            COMMENT "hmi_gen.py bringup"
            VERBATIM)
    else()
        set(_hmi "${BRINGUP_DIR}/hmi")
        message(STATUS "No Python 3: the HMI tables in hmi/ are used as they are")
    endif()
    target_sources(${BRINGUP_TARGET} PRIVATE "${_hmi}/bringup_hmi.cpp" "${_hmi}/bringup_hmi.h")
    target_include_directories(${BRINGUP_TARGET} PRIVATE "${_hmi}")
endif()
set_target_properties(${BRINGUP_TARGET} PROPERTIES SUFFIX ".elf")
target_include_directories(${BRINGUP_TARGET} PRIVATE ${INCLUDES})
target_compile_definitions(${BRINGUP_TARGET} PRIVATE ${DEFS})
target_compile_features(${BRINGUP_TARGET} PRIVATE cxx_std_17)
target_compile_options(${BRINGUP_TARGET} PRIVATE ${CPU_FLAGS} -Os -g -ffunction-sections -fdata-sections
    -Wall -Wextra
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -fno-threadsafe-statics>)
target_link_options(${BRINGUP_TARGET} PRIVATE ${CPU_FLAGS}
    "-T${BRINGUP_LINKER_SCRIPT}"
    --specs=nano.specs --specs=nosys.specs
    -Wl,--gc-sections "-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/${BRINGUP_TARGET}.map" -Wl,--print-memory-usage)
set_property(TARGET ${BRINGUP_TARGET} APPEND PROPERTY LINK_DEPENDS "${BRINGUP_LINKER_SCRIPT}")

add_custom_command(TARGET ${BRINGUP_TARGET} POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary ${BRINGUP_TARGET}.elf ${BRINGUP_TARGET}.bin
    COMMAND ${CMAKE_OBJCOPY} -O ihex ${BRINGUP_TARGET}.elf ${BRINGUP_TARGET}.hex
    COMMAND ${CMAKE_SIZE} ${BRINGUP_TARGET}.elf
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
