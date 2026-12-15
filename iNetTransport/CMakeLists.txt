# iNetTransport: network interfaces built on itransport.
#
#   inc/                     NetTypes.h, iNetDevice.h: the seam between a
#                            chip driver and the interface on it. No RTOS.
#   hw/freertos/{inc,src}    xNetInterface, xEthernet, xWifi, xClient:
#                            a driver thread, FreeRTOS queue, stream
#                            buffers and event groups
#   dhcp/ dns/ sntp/ mqtt/   DHCP, DNS, SNTP and MQTT clients as pure logic,
#                            each with a host test
#   http/                    HTTP/1.1 as pure logic: lexer (token stream), the
#                            server's request state machine, routes and
#                            responses, the client's URLs and response reader
#   sockets/                 SocketNetDevice: an iNetDevice on BSD sockets,
#                            lwIP's (STM32F207, ESP32) or the OS's; hw/lwip
#                            reads lwIP's netif for it
#   tls/                     HTTPS on mbedTLS (with MBEDTLS_DIR), PBKDF2
#                            passwords for http/'s WebAuth logins
#   storage/                 SPI NOR flash, LittleFS on it (LITTLEFS_DIR), and
#                            FatFs (an SD card): the web server's files,
#                            served and uploaded
#   w5500/                   WIZnet W5500 driver (SPI), a class template
#                            over its transport, with a host test
#   espat/                   ESP-AT Wi-Fi module driver (UART), likewise
#   winc1500/                Microchip ATWINC1500 Wi-Fi module driver (SPI),
#                            likewise (WINC_REF_DIR: checked against
#                            Microchip's own driver)
#   examples/                a W5500 echo server for the STM32L432KC
#   test/                    the FreeRTOS layer's threaded host test,
#                            the FreeRTOS simulation it runs on (stub/),
#                            and the simulated W5500 (sim/)
#
# Needs itransport's sensor_transport target. Built on its own, this
# file adds itransport from ITRANSPORT_DIR itself; a project that
# includes this folder with add_subdirectory() adds itransport first.
#
# Building and running the host tests on a PC (no FreeRTOS needed):
#   cmake -B build -DSENSOR_FW_HARDWARE=HOST -DITRANSPORT_BUILD_WIRINGPI=OFF \
#         -DSENSOR_FW_BUILD_TESTS=ON
#   cmake --build build
#   ctest --test-dir build
#
# For a target build, point FREERTOS_INCLUDE_DIRS at FreeRTOS's
# include/ folder, the port's folder (portable/GCC/ARM_CM4F for the
# STM32L4) and the folder holding FreeRTOSConfig.h (Core/Inc), and
# xnet is built too. The other options are itransport's, and sockets/'s
# (INET_SOCKETS_LWIP, LWIP_INCLUDE_DIRS).
#
# MBEDTLS_DIR: an mbedTLS 3.6 source tree. Builds tls/ (HTTPS), and with
# host tests on, Tls_test.
#
# LITTLEFS_DIR, FATFS_DIR: LittleFS and FatFs source trees; see
# storage/CMakeLists.txt.
#
# LWIP_DIR: an lwIP source tree (2.1 or later). With host tests on, lwIP
# is built for the PC from it (its Unix port, loopback only) and
# Lwip_test runs the interfaces over it.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.16)
    project(iNetTransport LANGUAGES CXX)

    option(SENSOR_FW_BUILD_TESTS "Build the host tests (no hardware, HAL or RTOS needed)" OFF)
    if(SENSOR_FW_BUILD_TESTS)
        enable_testing()
    endif()
endif()

set(ITRANSPORT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../iTransport/itransport
    CACHE PATH "The itransport folder to build against")

if(NOT TARGET sensor_transport)
    add_subdirectory(${ITRANSPORT_DIR} itransport)
endif()

# Static libraries are written to iNetTransport/lib rather than the build tree.
set(INET_LIB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/lib)

# --- inet_core -----------------------------------------------------------
# Header-only: the value types and the device interface every chip
# driver implements and every interface uses.
add_library(inet_core INTERFACE)
target_include_directories(inet_core INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/inc)
target_compile_features(inet_core INTERFACE cxx_std_17)

# --- xnet ----------------------------------------------------------------
# xEthernet/xWifi/xClient call FreeRTOS directly (queues, stream
# buffers, event groups), so they need its headers. Built only when
# FREERTOS_INCLUDE_DIRS is set; the host test compiles the same sources
# against test/stub instead.
set(FREERTOS_INCLUDE_DIRS "" CACHE STRING
    "FreeRTOS include/, the port folder, and the folder holding FreeRTOSConfig.h (;-separated)")
set(XNET_SOURCES
    hw/freertos/inc/xNetInterface.h
    hw/freertos/src/xNetInterface.cpp
    hw/freertos/inc/xEthernet.h
    hw/freertos/inc/xWifi.h
    hw/freertos/src/xWifi.cpp
    hw/freertos/inc/xClient.h
    hw/freertos/src/xClient.cpp
    hw/freertos/inc/xMqttClient.h
    hw/freertos/src/xMqttClient.cpp
    hw/freertos/inc/xHttpServer.h
    hw/freertos/src/xHttpServer.cpp
    hw/freertos/inc/xHttpClient.h
    hw/freertos/src/xHttpClient.cpp
)
if(NOT FREERTOS_INCLUDE_DIRS STREQUAL "")
    add_library(xnet STATIC ${XNET_SOURCES})
    target_include_directories(xnet PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
        ${FREERTOS_INCLUDE_DIRS}
    )
    target_compile_features(xnet PUBLIC cxx_std_17)
    set_target_properties(xnet PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${INET_LIB_DIR})
    target_link_libraries(xnet PUBLIC inet_core inet_mqtt inet_http)
endif()

# --- DHCP, DNS, SNTP and the chip drivers ----------------------------------
add_subdirectory(dhcp)
add_subdirectory(dns)
add_subdirectory(provision)
add_subdirectory(sntp)
add_subdirectory(mqtt)
add_subdirectory(http)
add_subdirectory(w5500)
add_subdirectory(espat)
add_subdirectory(winc1500)
add_subdirectory(ism43362)
add_subdirectory(sockets)
add_subdirectory(storage)
add_subdirectory(modbus)

# HTTPS (tls/), when mbedTLS's source is given.
set(MBEDTLS_DIR "" CACHE PATH "An mbedTLS 3.6 source tree, for HTTPS (tls/)")
if(NOT MBEDTLS_DIR STREQUAL "")
    add_subdirectory(tls)
endif()

# --- Host test -------------------------------------------------------------
# The real xnet sources on real threads, against test/stub (FreeRTOS
# simulated with std::thread) and the simulated W5500 in test/sim.
if(SENSOR_FW_BUILD_TESTS)
    find_package(Threads REQUIRED)
    list(TRANSFORM XNET_SOURCES PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
    add_executable(xNet_test test/xNet_test.cpp ${XNET_SOURCES})
    target_include_directories(xNet_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
        ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
    )
    target_link_libraries(xNet_test PRIVATE w5500_driver espat_driver winc1500_driver inet_mqtt inet_http Threads::Threads)
    add_test(NAME xNet_test COMMAND xNet_test)

    # The bring-up firmware's test services (a thread per client) on xWifi
    # and the simulated ATWINC1500, CMSIS-RTOS2 from test/stub_cmsis.
    set(BRINGUP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/examples/stm32l432kc_atwin1500c_bringup)
    add_executable(BringupServices_test test/BringupServices_test.cpp ${BRINGUP_DIR}/Core/Src/services.cpp
        hw/freertos/src/xNetInterface.cpp hw/freertos/src/xClient.cpp hw/freertos/src/xWifi.cpp)
    target_include_directories(BringupServices_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub_cmsis
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
        ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
        ${BRINGUP_DIR}/Core/Inc
    )
    target_link_libraries(BringupServices_test PRIVATE winc1500_driver Threads::Threads)
    add_test(NAME BringupServices_test COMMAND BringupServices_test)

    # xMqttClient on real threads: the MQTT thread and the W5500's driver
    # thread, with SimMqttBroker on the far end of the TCP connection.
    add_executable(xMqtt_test test/xMqtt_test.cpp ${XNET_SOURCES})
    target_include_directories(xMqtt_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
        ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
    )
    target_link_libraries(xMqtt_test PRIVATE w5500_driver inet_mqtt inet_http Threads::Threads)
    add_test(NAME xMqtt_test COMMAND xMqtt_test)

    # xHttpServer on real threads: the daemon, a thread per client, and
    # the W5500's driver thread, with simulated browsers at the far end.
    add_executable(xHttp_test test/xHttp_test.cpp ${XNET_SOURCES})
    target_include_directories(xHttp_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
        ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
    )
    target_link_libraries(xHttp_test PRIVATE w5500_driver inet_mqtt inet_http Threads::Threads)
    add_test(NAME xHttp_test COMMAND xHttp_test)

    # xHttpClient on the calling thread and the W5500's driver thread, with
    # a simulated HTTP server at the far end of the TCP connections.
    add_executable(xHttpClient_test test/xHttpClient_test.cpp ${XNET_SOURCES})
    target_include_directories(xHttpClient_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
        ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
    )
    target_link_libraries(xHttpClient_test PRIVATE w5500_driver inet_mqtt inet_http Threads::Threads)
    add_test(NAME xHttpClient_test COMMAND xHttpClient_test)

    # SocketNetDevice on the operating system's sockets: the interface,
    # the web server and clients over real TCP on the loopback, with curl.
    if(UNIX AND NOT INET_SOCKETS_LWIP)
        add_executable(SocketNetDevice_test sockets/test/SocketNetDevice_test.cpp ${XNET_SOURCES})
        target_include_directories(SocketNetDevice_test PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
            ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
            ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
        )
        target_link_libraries(SocketNetDevice_test PRIVATE inet_sockets inet_mqtt inet_http Threads::Threads)
        add_test(NAME SocketNetDevice_test COMMAND SocketNetDevice_test)
        # hw/esp32's Wi-Fi and NVS glue behind stand-in ESP-IDF headers.
        add_executable(esp32_wifi_test test/esp32/esp32_wifi_test.cpp hw/esp32/src/EspIdfWifi.cpp
            hw/esp32/src/EspIdfSettings.cpp)
        target_include_directories(esp32_wifi_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/esp32/sim
            ${CMAKE_CURRENT_SOURCE_DIR}/hw/esp32/inc)
        target_link_libraries(esp32_wifi_test PRIVATE inet_sockets inet_provision)
        add_test(NAME esp32_wifi_test COMMAND esp32_wifi_test)
        add_executable(SocketUdpServer_test sockets/test/SocketUdpServer_test.cpp)
        target_link_libraries(SocketUdpServer_test PRIVATE inet_sockets Threads::Threads)
        add_test(NAME SocketUdpServer_test COMMAND SocketUdpServer_test)
    endif()

    # The same tests again on itransport's Linux RTOS layer (hw/linux/rtos:
    # FreeRTOS's and CMSIS-RTOS2's calls on pthreads, as a Raspberry Pi runs
    # them) instead of test/stub: the xNet classes as the Pi's own build
    # would compile them. Tests that use test/stub's simrtos hooks
    # (xHttp_test, the bring-up tests) stay on the stub.
    if(TARGET linux_rtos)
        foreach(t xNet_test xMqtt_test xHttpClient_test)
            add_executable(${t}_linux test/${t}.cpp ${XNET_SOURCES})
            target_include_directories(${t}_linux PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
                ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
            )
            target_link_libraries(${t}_linux PRIVATE linux_rtos w5500_driver espat_driver winc1500_driver
                inet_mqtt inet_http)
            add_test(NAME ${t}_linux COMMAND ${t}_linux)
        endforeach()
        if(UNIX AND NOT INET_SOCKETS_LWIP)
            add_executable(SocketNetDevice_test_linux sockets/test/SocketNetDevice_test.cpp ${XNET_SOURCES})
            target_include_directories(SocketNetDevice_test_linux PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
                ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
            )
            target_link_libraries(SocketNetDevice_test_linux PRIVATE linux_rtos inet_sockets inet_mqtt inet_http)
            add_test(NAME SocketNetDevice_test_linux COMMAND SocketNetDevice_test_linux)
            # The Modbus TCP server over real sockets, a raw client and
            # pymodbus (skipped when python3 can't import it).
            add_executable(xModbusTcpServer_test_linux modbus/test/xModbusTcpServer_test.cpp
                modbus/hw/freertos/src/xModbusTcpServer.cpp ${XNET_SOURCES}
                ${IDISPLAY_DIR}/hmi/src/xTagTable.cpp)
            target_include_directories(xModbusTcpServer_test_linux PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
                ${CMAKE_CURRENT_SOURCE_DIR}/modbus/hw/freertos/inc
            )
            target_compile_definitions(xModbusTcpServer_test_linux PRIVATE
                MODBUS_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}/modbus/test")
            target_link_libraries(xModbusTcpServer_test_linux PRIVATE linux_rtos inet_sockets inet_mqtt inet_http inet_modbus)
            add_test(NAME xModbusTcpServer_test_linux COMMAND xModbusTcpServer_test_linux)
            set_tests_properties(xModbusTcpServer_test_linux PROPERTIES TIMEOUT 120)
        endif()
    endif()

    # HTTPS with logins, over the host's sockets, checked with curl and openssl.
    if(UNIX AND NOT INET_SOCKETS_LWIP AND TARGET inet_tls)
        add_executable(Tls_test tls/test/Tls_test.cpp ${XNET_SOURCES})
        target_include_directories(Tls_test PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
            ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
            ${CMAKE_CURRENT_SOURCE_DIR}/tls/test)
        target_link_libraries(Tls_test PRIVATE inet_tls inet_sockets inet_mqtt inet_http Threads::Threads)
        add_test(NAME Tls_test COMMAND Tls_test WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/tls)
    endif()
    # xMqttClient over TLS (MbedTlsClient), mutual TLS as AWS IoT Core
    # asks, through the simulated W5500 to an MbedTlsServer in front of
    # SimMqttBroker; and MbedTlsClient against openssl s_server.
    if(TARGET inet_tls)
        add_executable(xMqttTls_test tls/test/xMqttTls_test.cpp ${XNET_SOURCES})
        target_include_directories(xMqttTls_test PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
            ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
            ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
            ${CMAKE_CURRENT_SOURCE_DIR}/tls/test)
        target_link_libraries(xMqttTls_test PRIVATE inet_tls w5500_driver inet_mqtt inet_http Threads::Threads)
        add_test(NAME xMqttTls_test COMMAND xMqttTls_test)
        set_tests_properties(xMqttTls_test PROPERTIES TIMEOUT 120)
    endif()
    if(UNIX AND TARGET inet_tls)
        add_executable(MbedTlsClient_test tls/test/MbedTlsClient_test.cpp)
        target_include_directories(MbedTlsClient_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tls/test)
        target_link_libraries(MbedTlsClient_test PRIVATE inet_tls)
        add_test(NAME MbedTlsClient_test COMMAND MbedTlsClient_test)
    endif()
    # A device's own certificate, read back by openssl and mbedTLS.
    if(UNIX AND TARGET inet_tls)
        add_executable(DeviceCert_test tls/test/DeviceCert_test.cpp)
        target_link_libraries(DeviceCert_test PRIVATE inet_tls)
        add_test(NAME DeviceCert_test COMMAND DeviceCert_test)
    endif()

    # The UI changed without new firmware: uploads over HTTPS into LittleFS
    # on a simulated SPI flash, served back. Needs MBEDTLS_DIR and LITTLEFS_DIR.
    if(UNIX AND NOT INET_SOCKETS_LWIP AND TARGET inet_tls AND TARGET inet_littlefs)
        add_executable(StorageWeb_test storage/test/StorageWeb_test.cpp ${XNET_SOURCES})
        target_include_directories(StorageWeb_test PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
            ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
            ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
            ${CMAKE_CURRENT_SOURCE_DIR}/tls/test)
        target_link_libraries(StorageWeb_test PRIVATE inet_tls inet_littlefs inet_sockets inet_mqtt inet_http Threads::Threads)
        add_test(NAME StorageWeb_test COMMAND StorageWeb_test)
    endif()

    # The B-L475E-IOT01A bring-up's web HMI (web.cpp) as the firmware builds
    # it: the HMI page made by iDisplay's hmi_gen.py and embedded by its
    # tools/embed_pages.py, installed on LittleFS on a simulated MX25R6435F,
    # served on SocketNetDevice to curl. Needs LITTLEFS_DIR, Python 3 and the
    # bring-up, which lives in cgriffis46/STM32_L475_Examples: a clone next to
    # this repository's, or L475_EXAMPLES_DIR.
    set(L475_EXAMPLES_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../STM32_L475_Examples" CACHE PATH
        "A cgriffis46/STM32_L475_Examples checkout, for BringupWeb_test")
    find_package(Python3 COMPONENTS Interpreter)
    # tools/web_load.py (several web clients against a board) on a local stand-in.
    if(Python3_Interpreter_FOUND)
        add_test(NAME web_load_selftest
                 COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/web_load.py --self-test)
        set_tests_properties(web_load_selftest PROPERTIES TIMEOUT 120)
    endif()
    if(UNIX AND NOT INET_SOCKETS_LWIP AND TARGET inet_littlefs AND Python3_Interpreter_FOUND
       AND EXISTS "${L475_EXAMPLES_DIR}/b_l475e_iot01a_bringup/Core/Src/web.cpp")
        set(L475_DIR ${L475_EXAMPLES_DIR}/b_l475e_iot01a_bringup)
        set(IDISPLAY_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../iDisplay)
        set(L475_HMI ${CMAKE_CURRENT_BINARY_DIR}/l475_hmi)
        add_custom_command(OUTPUT ${L475_HMI}/bringup_preview.html
            COMMAND Python3::Interpreter ${IDISPLAY_DIR}/hmi/tools/hmi_gen.py ${L475_DIR}/hmi/bringup.json
                    --out-dir ${L475_HMI} --force
            DEPENDS ${L475_DIR}/hmi/bringup.json ${IDISPLAY_DIR}/hmi/tools/hmi_gen.py
                    ${IDISPLAY_DIR}/hmi/tools/hmi_render.js ${IDISPLAY_DIR}/hmi/tools/preview_template.html
            VERBATIM)
        add_custom_command(OUTPUT ${L475_HMI}/web_pages.cpp
            COMMAND Python3::Interpreter ${L475_DIR}/tools/embed_pages.py ${L475_HMI}/web_pages.cpp
                    /hmi.html=${L475_HMI}/bringup_preview.html --gzip
            DEPENDS ${L475_HMI}/bringup_preview.html ${L475_DIR}/tools/embed_pages.py
            VERBATIM)
        add_executable(BringupWeb_test test/BringupWeb_test.cpp ${L475_DIR}/Core/Src/web.cpp
            ${L475_DIR}/Core/Src/resetlog.cpp
            ${L475_HMI}/web_pages.cpp ${XNET_SOURCES} storage/src/QspiNorFlash.cpp
            ${IDISPLAY_DIR}/hmi/src/xTagTable.cpp ${IDISPLAY_DIR}/hmi/src/xTagJson.cpp ${IDISPLAY_DIR}/hmi/src/xHmi.cpp)
        target_include_directories(BringupWeb_test PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/test/stub_cmsis
            ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
            ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
            ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
            ${L475_DIR}/Core/Inc
            ${IDISPLAY_DIR}/hmi/inc ${IDISPLAY_DIR}/gui/inc ${IDISPLAY_DIR}/inc)
        target_compile_definitions(BringupWeb_test PRIVATE BRINGUP_LITTLEFS=1 BRINGUP_DIR="${L475_DIR}")
        target_link_libraries(BringupWeb_test PRIVATE inet_littlefs inet_sockets inet_mqtt inet_http Threads::Threads)
        # xHmi.cpp only for formatNumber(), as in the firmware: the rest
        # (and what it calls in iDisplay's core) is dropped, not linked.
        target_compile_options(BringupWeb_test PRIVATE -ffunction-sections -fdata-sections)
        target_link_options(BringupWeb_test PRIVATE -Wl,--gc-sections)
        add_test(NAME BringupWeb_test COMMAND BringupWeb_test)
        set_tests_properties(BringupWeb_test PROPERTIES TIMEOUT 120)
    endif()

    # The same over lwIP itself, built here for the PC.
    set(LWIP_DIR "" CACHE PATH "An lwIP source tree, to build Lwip_test")
    if(UNIX AND NOT LWIP_DIR STREQUAL "")
        enable_language(C)
        file(GLOB LWIP_HOST_SOURCES
            ${LWIP_DIR}/src/core/*.c ${LWIP_DIR}/src/core/ipv4/*.c ${LWIP_DIR}/src/api/*.c
            ${LWIP_DIR}/src/netif/ethernet.c ${LWIP_DIR}/contrib/ports/unix/port/sys_arch.c)
        set(LWIP_HOST_INCLUDES
            ${LWIP_DIR}/src/include
            ${LWIP_DIR}/contrib/ports/unix/port/include
            ${CMAKE_CURRENT_SOURCE_DIR}/sockets/test/lwip)
        add_library(lwip_host STATIC ${LWIP_HOST_SOURCES})
        target_include_directories(lwip_host PUBLIC ${LWIP_HOST_INCLUDES})
        target_link_libraries(lwip_host PUBLIC Threads::Threads)

        add_executable(Lwip_test sockets/test/Lwip_test.cpp
            sockets/src/SocketNetDevice.cpp sockets/src/SocketUdpServer.cpp hw/lwip/src/LwipNetif.cpp ${XNET_SOURCES})
        target_compile_definitions(Lwip_test PRIVATE INET_SOCKETS_LWIP)
        target_include_directories(Lwip_test PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
            ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
            ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
            ${CMAKE_CURRENT_SOURCE_DIR}/hw/lwip/inc
            ${CMAKE_CURRENT_SOURCE_DIR}/sockets/inc)
        target_link_libraries(Lwip_test PRIVATE lwip_host inet_core inet_dns inet_sntp inet_mqtt inet_http)
        add_test(NAME Lwip_test COMMAND Lwip_test)
    endif()
endif()
