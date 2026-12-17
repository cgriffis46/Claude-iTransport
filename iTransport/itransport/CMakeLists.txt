# itransport: transport interfaces and bus implementations.
#
# Pulled in with add_subdirectory() — by iTransport's own
# top-level CMakeLists.txt, or by another project that wants the
# transports, e.g. isensor/ or the safeTransport repository:
#
#   add_subdirectory(../iTransport/itransport itransport)
#
# Every option and cache variable it needs is declared here, so it
# does not depend on which project includes it.
#
# Sources use flat #include "Foo.h" — target_include_directories()
# below is what puts the right inc/ folders on the include path.

# Static libraries are written to itransport/lib rather than the build tree.
set(ITRANSPORT_LIB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/lib)

# --- Hardware platform selection ----------------------------------------
# Selects which concrete transport implementation gets built:
#   STM32    -> Stm32HalI2CTransport, Stm32HalSPITransport, Stm32HalSpiBlockTransport,
#               and their interrupt callbacks
#               (real CMSIS-RTOS2 mutex + notification, via FreeRtosTransport<TBus>)
#   ARDUINO  -> ArduinoWireTransport, for ANY Arduino-API target — including
#               a plain AVR Uno/Mega/Nano with no RTOS at all. Derives from
#               I2CTransport directly, not FreeRtosTransport<I2CTransport>; its
#               busy-wait/delay(1) fallback is what makes that possible.
#   RP2040   -> PicoI2CTransport, PicoSPITransport, PicoSpiBlockTransport,
#               PicoUartTransport, for a
#               Raspberry Pi Pico or Pico 2 (RP2040, or RP2350 on its Arm or
#               RISC-V cores), on the Pico SDK. Interrupt and DMA driven,
#               no RTOS needed. The including project must have called
#               pico_sdk_init() first.
#   HOST     -> no hardware transport at all: only the platform-independent
#               libraries, e.g. for building the host tests on a PC.
#
# Zephyr has no value here: a Zephyr application compiles what it needs
# from hw/zephyr itself (ZephyrSpiBlockTransport; see
# iRadio/examples/zephyr). Its host test is built below.
# Nor has ESP-IDF: an ESP-IDF application compiles hw/esp32's
# EspIdfUartTransport, EspIdfI2CTransport and the CMSIS-RTOS2 shim
# (EspIdfCmsisOs2.cpp) in its own component (see safeTransport's
# examples/esp32 and ESP32-xSensor-Library). Their host tests are built
# below too; the shim's needs FREERTOS_KERNEL_DIR.
#
#   cmake -B build -DSENSOR_FW_HARDWARE=ARDUINO ...
#
# Every hardware-specific source file carries its platform in the
# filename (Stm32*, Arduino*) precisely so it's obvious at a glance
# which files this flag controls and which (ISensorTransport.h,
# I2CTransport, SPITransport, SensorBase, BMP280Sensor) are shared.
set(SENSOR_FW_HARDWARE "STM32" CACHE STRING
    "Target hardware platform for the transport implementation: STM32, ARDUINO, RP2040 or HOST")
set_property(CACHE SENSOR_FW_HARDWARE PROPERTY STRINGS STM32 ARDUINO RP2040 HOST)

if(NOT SENSOR_FW_HARDWARE MATCHES "^(STM32|ARDUINO|RP2040|HOST)$")
    message(FATAL_ERROR
        "SENSOR_FW_HARDWARE is '${SENSOR_FW_HARDWARE}' — expected STM32, ARDUINO, RP2040 or HOST.\n"
        "  cmake -B build -DSENSOR_FW_HARDWARE=STM32 ...\n"
        "  cmake -B build -DSENSOR_FW_HARDWARE=ARDUINO ...\n"
        "  cmake -B build -DSENSOR_FW_HARDWARE=RP2040 ...   (from a Pico SDK project)\n"
        "  cmake -B build -DSENSOR_FW_HARDWARE=HOST ...")
endif()

option(ITRANSPORT_BUILD_WIRINGPI
    "Build WiringPiTransportLibrary (Raspberry Pi; needs WIRINGPI_INCLUDE_DIR)" ON)
option(SENSOR_FW_BUILD_TESTS
    "Build the host tests (no hardware, HAL or RTOS needed)" OFF)
# The debug log and pins (inc/DebugLog.h): 0 off, 1 faults, 2 + events,
# 3 + per-transfer trace. PUBLIC, so the drivers built on itransport get
# the same level.
set(ITRANSPORT_DEBUG 0 CACHE STRING "Debug log level: 0 off, 1 faults, 2 events, 3 trace")

# --- sensor_transport ----------------------------------------------------
# I2CTransport/SPITransport are now fully hardware- AND platform-agnostic:
# no STM32 types, no RTOS header, nothing. Every real primitive
# (mutex acquire/release, transfer-completion wait) is a virtual hook
# with a working, if less efficient, default — see I2CTransport.h.
add_library(sensor_transport STATIC
    inc/ISensorTransport.h
    inc/iTransport.h
    inc/iClock.h
    inc/BusTransport.h
    src/BusTransport.cpp
    inc/I2CTransport.h
    src/I2CTransport.cpp
    inc/SPITransport.h
    src/SPITransport.cpp
    inc/iTransportOneWire.h
    inc/OneWireUartTransport.h
    src/OneWireUartTransport.cpp
    inc/iBlockTransport.h
    inc/SpiBlockTransport.h
    src/SpiBlockTransport.cpp
    inc/I2cBlockTransport.h
    src/I2cBlockTransport.cpp
    inc/DebugLog.h
    src/DebugLog.cpp
    inc/ModbusRtu.h
    inc/ModbusRtuMaster.h
    src/ModbusRtuMaster.cpp
)

target_include_directories(sensor_transport PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
)

target_compile_features(sensor_transport PUBLIC cxx_std_17)

if(NOT ITRANSPORT_DEBUG STREQUAL "0")
    target_compile_definitions(sensor_transport PUBLIC ITRANSPORT_DEBUG=${ITRANSPORT_DEBUG})
endif()

set_target_properties(sensor_transport PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${ITRANSPORT_LIB_DIR})

# --- Hardware transport library -----------------------------------------
# At most one of these blocks runs, based on SENSOR_FW_HARDWARE.
# Either way, HARDWARE_TRANSPORT_LIBRARY ends up set to whichever
# target was actually built, so anything further down (or a top-level
# project) can write target_link_libraries(app PUBLIC
# ${HARDWARE_TRANSPORT_LIBRARY}) without caring which hardware it is.
# For HOST it stays empty.
set(HARDWARE_TRANSPORT_LIBRARY "")

if(SENSOR_FW_HARDWARE STREQUAL "STM32")

    # --- CMSIS-RTOS2 header ----------------------------------------------
    # FreeRtosTransport<TBus> calls osMutexAcquire()/osThreadFlagsWait() —
    # a real RTOS dependency, scoped to this library rather than the
    # whole build. sensor_transport itself needs no RTOS at all.
    set(CMSIS_RTOS_INCLUDE_DIR "" CACHE PATH "Directory containing cmsis_os2.h")
    if(CMSIS_RTOS_INCLUDE_DIR STREQUAL "")
        message(FATAL_ERROR
            "CMSIS_RTOS_INCLUDE_DIR is not set. Point it at the directory "
            "containing cmsis_os2.h, e.g.:\n"
            "  cmake -B build -DCMSIS_RTOS_INCLUDE_DIR=/path/to/Middlewares/.../CMSIS_RTOS_V2 ...\n"
            "(Needed by Stm32TransportLibrary's FreeRtosTransport — NOT by\n"
            " sensor_transport itself, which has no RTOS dependency.)")
    endif()

    # stm32f4xx_hal.h now lives entirely inside Stm32HalI2CTransport.h/
    # Stm32HalSPITransport.h/Stm32I2CItCallbacks.cpp — sensor_transport
    # itself never needs it. This is the only place STM32_HAL_INCLUDE_DIR
    # is required.
    set(STM32_HAL_INCLUDE_DIR "" CACHE PATH "Directory containing stm32f4xx_hal.h (or your STM32 family's HAL header)")
    if(STM32_HAL_INCLUDE_DIR STREQUAL "")
        message(FATAL_ERROR
            "STM32_HAL_INCLUDE_DIR is not set. Point it at the directory "
            "containing stm32f4xx_hal.h, e.g.:\n"
            "  cmake -B build -DSENSOR_FW_HARDWARE=STM32 -DSTM32_HAL_INCLUDE_DIR=/path/to/Drivers/STM32F4xx_HAL_Driver/Inc ...")
    endif()

    # The STM32 transport headers include the project's own main.h
    # (which pulls in the right HAL header for the target family), so
    # the directory holding main.h must be on the include path too.
    set(STM32_PROJECT_INCLUDE_DIR "" CACHE PATH
        "Directory holding the CubeMX project's main.h and *_hal_conf.h (Core/Inc)")
    if(STM32_PROJECT_INCLUDE_DIR STREQUAL "")
        message(FATAL_ERROR
            "STM32_PROJECT_INCLUDE_DIR is not set. Point it at the CubeMX "
            "project's Core/Inc, the directory containing main.h, e.g.:\n"
            "  cmake -B build -DSENSOR_FW_HARDWARE=STM32 -DSTM32_PROJECT_INCLUDE_DIR=/path/to/project/Core/Inc ...")
    endif()

    # FreeRtosTransport<TBus> (header-only template) supplies the real
    # osMutexAcquire()/osMutexRelease()/osThreadFlagsSet()/
    # osThreadFlagsWait() calls that BusTransport's default hooks are
    # RTOS-free fallbacks for, once for I2C and SPI alike.
    # Stm32HalI2CTransport and Stm32HalSPITransport derive from
    # FreeRtosTransport<I2CTransport>/FreeRtosTransport<SPITransport>
    # to get real cross-task exclusion and to be woken by the bus
    # interrupt, rather than the polling/no-op defaults. Needs
    # CMSIS_RTOS_INCLUDE_DIR on top of STM32_HAL_INCLUDE_DIR.
    #
    # Stm32I2CItCallbacks.cpp/Stm32SpiItCallbacks.cpp/Stm32UartItCallbacks.cpp
    # override the HAL's weak callbacks. Listed here they end up inside
    # a static library, where the linker will not pull them in over the
    # HAL's own weak defaults — compile them into the application
    # itself (or link this library whole-archive) for them to take effect.
    #
    # Stm32HalI2CTransport/Stm32HalSPITransport are the only classes in
    # this codebase that call HAL_I2C_*/HAL_SPI_* functions directly —
    # everything generic lives in I2CTransport/SPITransport, which this
    # links against. Stm32I2CItCallbacks.cpp is the HAL ISR callback
    # glue (HAL_I2C_MemTxCpltCallback etc.) that feeds
    # I2CTransport::onTransferComplete() — bundled here since it only
    # makes sense alongside Stm32HalI2CTransport.
    add_library(Stm32TransportLibrary STATIC
        hw/freertos/inc/FreeRtosTransport.h
        hw/stm32/inc/Stm32HalI2CTransport.h
        hw/stm32/src/Stm32HalI2CTransport.cpp
        hw/stm32/inc/Stm32HalSPITransport.h
        hw/stm32/src/Stm32HalSPITransport.cpp
        hw/stm32/inc/Stm32HalSpiBlockTransport.h
        hw/stm32/src/Stm32HalSpiBlockTransport.cpp
        hw/stm32/inc/Stm32HalI2cBlockTransport.h
        hw/stm32/src/Stm32HalI2cBlockTransport.cpp
        hw/stm32/src/Stm32I2CItCallbacks.cpp
        hw/stm32/src/Stm32SpiItCallbacks.cpp
        hw/stm32/inc/Stm32HalOneWireTransport.h
        hw/stm32/src/Stm32HalOneWireTransport.cpp
        hw/stm32/inc/Stm32HalUartTransport.h
        hw/stm32/src/Stm32HalUartTransport.cpp
        hw/stm32/src/Stm32UartItCallbacks.cpp
        hw/stm32/inc/Stm32RtcClock.h
        hw/stm32/src/Stm32RtcClock.cpp
    )

    target_include_directories(Stm32TransportLibrary PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/stm32/inc
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
        ${STM32_PROJECT_INCLUDE_DIR}
        ${STM32_HAL_INCLUDE_DIR}
        ${CMSIS_RTOS_INCLUDE_DIR}
    )

    target_compile_features(Stm32TransportLibrary PUBLIC cxx_std_17)

    set_target_properties(Stm32TransportLibrary PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${ITRANSPORT_LIB_DIR})

    target_link_libraries(Stm32TransportLibrary PUBLIC sensor_transport)

    set(HARDWARE_TRANSPORT_LIBRARY Stm32TransportLibrary)

elseif(SENSOR_FW_HARDWARE STREQUAL "ARDUINO")

    # ArduinoWireTransport.h #includes <Arduino.h> and <Wire.h> directly
    # — that's the Arduino core, not part of this repo. NOT included:
    # cmsis_os2.h — this transport derives from I2CTransport directly,
    # not FreeRtosTransport<I2CTransport>, so it needs no RTOS at all, working on
    # a plain AVR Uno/Mega/Nano as much as on something FreeRTOS-backed.
    set(ARDUINO_CORE_INCLUDE_DIR "" CACHE PATH "Directory containing Wire.h and the rest of the Arduino core headers")
    if(ARDUINO_CORE_INCLUDE_DIR STREQUAL "")
        message(FATAL_ERROR
            "ARDUINO_CORE_INCLUDE_DIR is not set. Point it at the directory "
            "containing Wire.h, e.g.:\n"
            "  cmake -B build -DSENSOR_FW_HARDWARE=ARDUINO -DARDUINO_CORE_INCLUDE_DIR=/path/to/cores/esp32 ...")
    endif()

    add_library(ArduinoTransportLibrary STATIC
        hw/arduino/inc/ArduinoWireTransport.h
        hw/arduino/src/ArduinoWireTransport.cpp
    )

    target_include_directories(ArduinoTransportLibrary PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/arduino/inc
        ${ARDUINO_CORE_INCLUDE_DIR}
    )

    target_compile_features(ArduinoTransportLibrary PUBLIC cxx_std_17)

    set_target_properties(ArduinoTransportLibrary PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${ITRANSPORT_LIB_DIR})

    target_link_libraries(ArduinoTransportLibrary PUBLIC sensor_transport)

    set(HARDWARE_TRANSPORT_LIBRARY ArduinoTransportLibrary)

elseif(SENSOR_FW_HARDWARE STREQUAL "RP2040")

    # The Pico SDK's own CMake supplies the hardware_* and pico_sync
    # targets, so this has to be added from a project that has already
    # included pico_sdk_import.cmake and called pico_sdk_init().
    if(NOT COMMAND pico_sdk_init)
        message(FATAL_ERROR
            "SENSOR_FW_HARDWARE=RP2040 needs the Pico SDK: add itransport from a project that "
            "includes pico_sdk_import.cmake and calls pico_sdk_init() first.")
    endif()

    # PicoI2CTransport: an interrupt-driven state machine on the I2C
    # controller's FIFOs. PicoSPITransport: two DMA channels a transfer,
    # finished by the DMA interrupt, with a GPIO chip-select.
    # PicoUartTransport: the iTransport byte stream, received from the
    # UART interrupt and sent by DMA. Each installs its own interrupt
    # handler (shared), so unlike STM32 there is no callbacks file for
    # the application to add. PicoSyncTransport<TBus> optionally locks
    # a bus with a mutex_t for use from both cores.
    add_library(PicoTransportLibrary STATIC
        hw/rp2040/inc/PicoSyncTransport.h
        hw/rp2040/inc/PicoI2CTransport.h
        hw/rp2040/src/PicoI2CTransport.cpp
        hw/rp2040/inc/PicoSpiDma.h
        hw/rp2040/src/PicoSpiDma.cpp
        hw/rp2040/inc/PicoSPITransport.h
        hw/rp2040/src/PicoSPITransport.cpp
        hw/rp2040/inc/PicoSpiBlockTransport.h
        hw/rp2040/src/PicoSpiBlockTransport.cpp
        hw/rp2040/inc/PicoUartTransport.h
        hw/rp2040/src/PicoUartTransport.cpp
    )

    target_include_directories(PicoTransportLibrary PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/rp2040/inc
    )

    target_compile_features(PicoTransportLibrary PUBLIC cxx_std_17)

    set_target_properties(PicoTransportLibrary PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${ITRANSPORT_LIB_DIR})

    target_link_libraries(PicoTransportLibrary PUBLIC
        sensor_transport hardware_i2c hardware_spi hardware_uart hardware_dma hardware_irq hardware_gpio pico_sync)

    set(HARDWARE_TRANSPORT_LIBRARY PicoTransportLibrary)

endif()

# Visible to whichever project add_subdirectory()'d this one.
set(HARDWARE_TRANSPORT_LIBRARY ${HARDWARE_TRANSPORT_LIBRARY} PARENT_SCOPE)

# --- WiringPiTransportLibrary --------------------------------------------
# WiringPiTransport/WiringPiI2cTransport extend ISensorTransport
# directly, not I2CTransport — WiringPi's calls are all synchronous,
# so none of I2CTransport's mutex-arbitration/transfer-notification
# machinery would do anything useful here (see WiringPiTransport.h).
# Not gated behind SENSOR_FW_HARDWARE: this isn't competing with the
# STM32/ARDUINO choice above for the same role, it's a separate
# concrete option a Raspberry Pi project links against directly.
# Turn it off with -DITRANSPORT_BUILD_WIRINGPI=OFF when there is no
# WiringPi to build against.
if(ITRANSPORT_BUILD_WIRINGPI)
    set(WIRINGPI_INCLUDE_DIR "" CACHE PATH "Directory containing wiringPiI2C.h (and the rest of WiringPi's headers)")
    if(WIRINGPI_INCLUDE_DIR STREQUAL "")
        message(FATAL_ERROR
            "WIRINGPI_INCLUDE_DIR is not set. Point it at the directory "
            "containing wiringPiI2C.h, e.g.:\n"
            "  cmake -B build -DWIRINGPI_INCLUDE_DIR=/usr/include ...\n"
            "or leave WiringPiTransportLibrary out with -DITRANSPORT_BUILD_WIRINGPI=OFF.")
    endif()

    add_library(WiringPiTransportLibrary STATIC
        hw/linux/inc/IFileTransport.h
        hw/linux/src/IFileTransport.cpp
        hw/linux/inc/WiringPiTransport.h
        hw/linux/inc/WiringPiI2cTransport.h
        hw/linux/src/WiringPiI2cTransport.cpp
    )

    target_include_directories(WiringPiTransportLibrary PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/linux/inc
        ${WIRINGPI_INCLUDE_DIR}
    )

    target_compile_features(WiringPiTransportLibrary PUBLIC cxx_std_17)

    set_target_properties(WiringPiTransportLibrary PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${ITRANSPORT_LIB_DIR})

    # sem_wait()/sem_post() (IFileTransport) live in libpthread on older
    # glibc versions — merged into libc directly on 2.34+, but not
    # guaranteed on every target. find_package(Threads) + Threads::Threads
    # is the portable way to get whichever is actually needed.
    find_package(Threads REQUIRED)
    target_link_libraries(WiringPiTransportLibrary PUBLIC Threads::Threads)

    target_link_libraries(WiringPiTransportLibrary PUBLIC sensor_transport)
endif()

# --- linux_rtos ----------------------------------------------------------
# FreeRTOS's API and CMSIS-RTOS2 on pthreads (hw/linux/rtos), so the
# hw/freertos classes and the x* drivers run on a Raspberry Pi or any Linux
# machine. Linux only (pthread_getattr_np, mincore, sem_post from a signal
# handler). Its include folder holds FreeRTOS.h, task.h... and ARM's
# cmsis_os2.h: link it instead of putting a FreeRTOS kernel's on the path.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    option(ITRANSPORT_BUILD_LINUX_RTOS "Build linux_rtos (FreeRTOS and CMSIS-RTOS2 APIs on pthreads)" ON)
else()
    set(ITRANSPORT_BUILD_LINUX_RTOS OFF)
endif()
if(ITRANSPORT_BUILD_LINUX_RTOS)
    find_package(Threads REQUIRED)
    set(LINUX_RTOS_SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/linux/rtos/src/LinuxRtos.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/linux/rtos/src/LinuxCmsisOs2.cpp)
    add_library(linux_rtos STATIC ${LINUX_RTOS_SOURCES})
    target_include_directories(linux_rtos PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/hw/linux/rtos/inc)
    target_compile_features(linux_rtos PUBLIC cxx_std_14)
    target_link_libraries(linux_rtos PUBLIC Threads::Threads)
    set_target_properties(linux_rtos PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${ITRANSPORT_LIB_DIR})

    if(SENSOR_FW_BUILD_TESTS)
        add_executable(linux_rtos_test hw/linux/rtos/test/linux_rtos_test.cpp)
        target_link_libraries(linux_rtos_test PRIVATE linux_rtos)
        add_test(NAME linux_rtos_test COMMAND linux_rtos_test)
        set_tests_properties(linux_rtos_test PROPERTIES TIMEOUT 60)

        # The same under ThreadSanitizer, with the layer's sources compiled
        # into it (an instrumented copy), when the compiler has TSan.
        include(CheckCXXSourceCompiles)
        set(CMAKE_REQUIRED_FLAGS -fsanitize=thread)
        set(CMAKE_REQUIRED_LINK_OPTIONS -fsanitize=thread)
        check_cxx_source_compiles("int main() { return 0; }" ITRANSPORT_HAVE_TSAN)
        unset(CMAKE_REQUIRED_FLAGS)
        unset(CMAKE_REQUIRED_LINK_OPTIONS)
        if(ITRANSPORT_HAVE_TSAN)
            add_executable(linux_rtos_tsan_test hw/linux/rtos/test/linux_rtos_test.cpp ${LINUX_RTOS_SOURCES})
            target_include_directories(linux_rtos_tsan_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/hw/linux/rtos/inc)
            target_compile_options(linux_rtos_tsan_test PRIVATE -fsanitize=thread -O1 -g)
            target_link_options(linux_rtos_tsan_test PRIVATE -fsanitize=thread)
            target_link_libraries(linux_rtos_tsan_test PRIVATE Threads::Threads)
            add_test(NAME linux_rtos_tsan_test COMMAND linux_rtos_tsan_test)
            set_tests_properties(linux_rtos_tsan_test PROPERTIES TIMEOUT 120)
        endif()
    endif()
endif()

# --- Host tests ----------------------------------------------------------
# Each test fakes only the hardware calls (stub/ for CMSIS-RTOS2,
# stub_hal/ for the STM32 HAL UART), so they build and run on a PC
# whatever SENSOR_FW_HARDWARE is set to. Run them with ctest.
if(SENSOR_FW_BUILD_TESTS)
    add_executable(itransport_test test/itransport_test.cpp)
    target_link_libraries(itransport_test PRIVATE sensor_transport)
    add_test(NAME itransport_test COMMAND itransport_test)

    # The debug log and the bus hooks, always at level 3 (its own copies
    # of the sources, so the level of sensor_transport doesn't matter),
    # and debug_log_off.cpp at level 0.
    add_executable(debug_log_test
        test/debug_log_test.cpp
        test/debug_log_off.cpp
        src/DebugLog.cpp
        src/BusTransport.cpp
        src/I2CTransport.cpp
    )
    target_include_directories(debug_log_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/inc)
    target_compile_definitions(debug_log_test PRIVATE ITRANSPORT_DEBUG=3)
    target_compile_features(debug_log_test PRIVATE cxx_std_17)
    add_test(NAME debug_log_test COMMAND debug_log_test)

    add_executable(onewire_test test/onewire_test.cpp)
    target_link_libraries(onewire_test PRIVATE sensor_transport)
    add_test(NAME onewire_test COMMAND onewire_test)

    add_executable(modbus_rtu_master_test test/modbus_rtu_master_test.cpp)
    target_link_libraries(modbus_rtu_master_test PRIVATE sensor_transport)
    add_test(NAME modbus_rtu_master_test COMMAND modbus_rtu_master_test)

    add_executable(spi_block_transport_test test/spi_block_transport_test.cpp)
    target_include_directories(spi_block_transport_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
    )
    target_link_libraries(spi_block_transport_test PRIVATE sensor_transport)
    add_test(NAME spi_block_transport_test COMMAND spi_block_transport_test)

    add_executable(i2c_block_transport_test test/i2c_block_transport_test.cpp)
    target_include_directories(i2c_block_transport_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
    )
    target_link_libraries(i2c_block_transport_test PRIVATE sensor_transport)
    add_test(NAME i2c_block_transport_test COMMAND i2c_block_transport_test)

    add_executable(freertos_transport_test test/freertos_transport_test.cpp)
    target_include_directories(freertos_transport_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
    )
    target_link_libraries(freertos_transport_test PRIVATE sensor_transport)
    add_test(NAME freertos_transport_test COMMAND freertos_transport_test)

    # Builds the real Stm32HalUartTransport/Stm32UartItCallbacks sources
    # against the simulated HAL in stub_hal/.
    add_executable(stm32_uart_transport_test
        test/stm32_uart_transport_test.cpp
        test/stub_hal/fake_hal.cpp
        hw/stm32/src/Stm32HalUartTransport.cpp
        hw/stm32/src/Stm32UartItCallbacks.cpp
    )
    target_include_directories(stm32_uart_transport_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub_hal
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/stm32/inc
    )
    target_link_libraries(stm32_uart_transport_test PRIVATE sensor_transport)
    add_test(NAME stm32_uart_transport_test COMMAND stm32_uart_transport_test)

    # The real Stm32HalSpiBlockTransport/Stm32SpiItCallbacks sources against
    # the simulated HAL SPI in stub_hal_spi/ (whose receive sends the
    # buffer, as ST's does).
    add_executable(stm32_spi_block_transport_test
        test/stm32_spi_block_transport_test.cpp
        test/stub_hal_spi/fake_spi_hal.cpp
        hw/stm32/src/Stm32HalSpiBlockTransport.cpp
        hw/stm32/src/Stm32SpiItCallbacks.cpp
    )
    target_include_directories(stm32_spi_block_transport_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub_hal_spi
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/stm32/inc
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
    )
    target_link_libraries(stm32_spi_block_transport_test PRIVATE sensor_transport)
    add_test(NAME stm32_spi_block_transport_test COMMAND stm32_spi_block_transport_test)

    # The real Stm32RtcClock.cpp against the simulated RTC in stub_hal_rtc/.
    add_executable(stm32_rtc_clock_test
        test/stm32_rtc_clock_test.cpp
        test/stub_hal_rtc/fake_rtc.cpp
        hw/stm32/src/Stm32RtcClock.cpp
    )
    target_include_directories(stm32_rtc_clock_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub_hal_rtc
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/stm32/inc
    )
    target_link_libraries(stm32_rtc_clock_test PRIVATE sensor_transport)
    add_test(NAME stm32_rtc_clock_test COMMAND stm32_rtc_clock_test)

    # The real Pico transports against a simulation of the RP2040's I2C
    # controller, SPI, UART and DMA, behind stand-in Pico SDK headers
    # (test/rp2040/sim/).
    add_executable(pico_transport_test
        test/rp2040/pico_transport_test.cpp
        test/rp2040/sim/pico_sim.cpp
        hw/rp2040/src/PicoI2CTransport.cpp
        hw/rp2040/src/PicoSpiDma.cpp
        hw/rp2040/src/PicoSPITransport.cpp
        hw/rp2040/src/PicoSpiBlockTransport.cpp
        hw/rp2040/src/PicoUartTransport.cpp
    )
    target_include_directories(pico_transport_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/rp2040/sim
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/rp2040/inc
    )
    target_link_libraries(pico_transport_test PRIVATE sensor_transport)
    add_test(NAME pico_transport_test COMMAND pico_transport_test)

    # The same, simulating the RP2350: 16 DMA channels, 4 DMA interrupt
    # lines and its own interrupt numbers.
    add_executable(pico_transport_test_rp2350
        test/rp2040/pico_transport_test.cpp
        test/rp2040/sim/pico_sim.cpp
        hw/rp2040/src/PicoI2CTransport.cpp
        hw/rp2040/src/PicoSpiDma.cpp
        hw/rp2040/src/PicoSPITransport.cpp
        hw/rp2040/src/PicoSpiBlockTransport.cpp
        hw/rp2040/src/PicoUartTransport.cpp
    )
    target_compile_definitions(pico_transport_test_rp2350 PRIVATE SIM_RP2350)
    target_include_directories(pico_transport_test_rp2350 PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/rp2040/sim
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/rp2040/inc
    )
    target_link_libraries(pico_transport_test_rp2350 PRIVATE sensor_transport)
    add_test(NAME pico_transport_test_rp2350 COMMAND pico_transport_test_rp2350)

    # The real ZephyrSpiBlockTransport behind stand-in Zephyr headers
    # (test/zephyr/sim/).
    add_executable(zephyr_spi_block_test
        test/zephyr/zephyr_spi_block_test.cpp
        hw/zephyr/src/ZephyrSpiBlockTransport.cpp
    )
    target_include_directories(zephyr_spi_block_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/zephyr/sim
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/zephyr/inc
    )
    target_link_libraries(zephyr_spi_block_test PRIVATE sensor_transport)
    add_test(NAME zephyr_spi_block_test COMMAND zephyr_spi_block_test)

    # The real EspIdfUartTransport behind stand-in ESP-IDF headers
    # (test/esp32/sim/).
    add_executable(esp32_uart_test
        test/esp32/esp32_uart_test.cpp
        hw/esp32/src/EspIdfUartTransport.cpp
    )
    target_include_directories(esp32_uart_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/esp32/sim
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/esp32/inc
    )
    target_link_libraries(esp32_uart_test PRIVATE sensor_transport)
    add_test(NAME esp32_uart_test COMMAND esp32_uart_test)

    # The real EspIdfI2CTransport (and its bus worker) behind the same
    # stand-in ESP-IDF headers, with a single threaded CMSIS-RTOS2
    # (test/esp32/SimCmsis.h) over ARM's real cmsis_os2.h.
    add_executable(esp32_i2c_test
        test/esp32/esp32_i2c_test.cpp
        hw/esp32/src/EspIdfI2CTransport.cpp
    )
    target_include_directories(esp32_i2c_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/esp32/sim
        ${CMAKE_CURRENT_SOURCE_DIR}/test/esp32
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/esp32/inc
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
    )
    target_link_libraries(esp32_i2c_test PRIVATE sensor_transport)
    add_test(NAME esp32_i2c_test COMMAND esp32_i2c_test)

    # The real EspIdfOneWireTransport behind the same stand-ins, on a
    # simulated 1-Wire line with a DS18B20 (test/esp32/SimOneWireLine.h).
    add_executable(esp32_onewire_test
        test/esp32/esp32_onewire_test.cpp
        hw/esp32/src/EspIdfOneWireTransport.cpp
    )
    target_include_directories(esp32_onewire_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/esp32/sim
        ${CMAKE_CURRENT_SOURCE_DIR}/test/esp32
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/esp32/inc
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
    )
    target_link_libraries(esp32_onewire_test PRIVATE sensor_transport)
    add_test(NAME esp32_onewire_test COMMAND esp32_onewire_test)

    # The real EspIdfAdcScanner behind the same stand-ins (sim/esp_adc: a
    # DMA that hands out queued frames, a calibration with a known line).
    add_executable(esp32_adc_test
        test/esp32/esp32_adc_test.cpp
        hw/esp32/src/EspIdfAdcScanner.cpp
    )
    target_include_directories(esp32_adc_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/esp32/sim
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/esp32/inc
    )
    target_link_libraries(esp32_adc_test PRIVATE sensor_transport)
    add_test(NAME esp32_adc_test COMMAND esp32_adc_test)

    # The CMSIS-RTOS2 shim on FreeRTOS's own kernel (its POSIX port), and
    # EspIdfI2CTransport on the shim with a real worker task. Needs a
    # FreeRTOS-Kernel checkout, V10.5.1 as in ESP-IDF v5.3.2:
    #   git clone --branch V10.5.1 https://github.com/FreeRTOS/FreeRTOS-Kernel
    set(FREERTOS_KERNEL_DIR "" CACHE PATH "FreeRTOS-Kernel source, for esp32_cmsis_os2_test")
    if(FREERTOS_KERNEL_DIR)
        enable_language(C)                     # the kernel is C
        set(_k ${FREERTOS_KERNEL_DIR})
        add_library(freertos_posix_kernel STATIC
            ${_k}/tasks.c ${_k}/queue.c ${_k}/list.c ${_k}/timers.c
            ${_k}/portable/MemMang/heap_3.c
            ${_k}/portable/ThirdParty/GCC/Posix/port.c
            ${_k}/portable/ThirdParty/GCC/Posix/utils/wait_for_event.c
        )
        target_include_directories(freertos_posix_kernel PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}/test/esp32/kernel
            ${_k}/include
            ${_k}/portable/ThirdParty/GCC/Posix
            ${_k}/portable/ThirdParty/GCC/Posix/utils
        )
        find_package(Threads REQUIRED)
        target_link_libraries(freertos_posix_kernel PUBLIC Threads::Threads)
        add_executable(esp32_cmsis_os2_test
            test/esp32/esp32_cmsis_os2_test.cpp
            hw/esp32/src/EspIdfCmsisOs2.cpp
            hw/esp32/src/EspIdfI2CTransport.cpp
        )
        # The kernel's wrappers (test/esp32/kernel) come before the
        # single threaded stand-ins in test/esp32/sim, which give only
        # driver/i2c_master.h and esp_err.h here.
        target_include_directories(esp32_cmsis_os2_test PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/test/esp32/kernel
            ${CMAKE_CURRENT_SOURCE_DIR}/test/esp32/sim
            ${CMAKE_CURRENT_SOURCE_DIR}/hw/esp32/inc
            ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
        )
        target_link_libraries(esp32_cmsis_os2_test PRIVATE freertos_posix_kernel sensor_transport)
        add_test(NAME esp32_cmsis_os2_test COMMAND esp32_cmsis_os2_test)
    endif()
endif()
