# iRadio: radio transceivers and the protocols spoken over them.
#
#   rfm69/inc/          RFM69Regs.h: the SX1231 / RFM69 registers used here
#   davis/              davis_protocol: the Davis ISS protocol (hop tables,
#                       CRC, packet decode), DavisSchedule (which channel
#                       when) and DavisWeather (a station's latest readings),
#                       pure logic; DavisIss, the transmitting side (a
#                       simulated VP2 ISS: packets, sequence, gust, frame)
#                       davis_rfm69: the receiver, a class template over its
#                       transport (header only, inc/davis_rfm69.h)
#                       davis_sx1276: the same receiver on an RFM95W / SX1276
#                       in FSK mode (header only, inc/davis_sx1276.h)
#   hw/freertos/        xdavis.h: a receiver in its own FreeRTOS task,
#                       with a packet queue, a log stream buffer and DIO0
#                       (and DIO2) wake-up; xdavis_rfm69 and xdavis_sx1276
#                       (header only)
#   rfm95/              rfm95: the HopeRF RFM95W / Semtech SX1276 LoRa radio,
#                       a class template over its transport (header only),
#                       xrfm95 (CMSIS-RTOS2), SX1276Regs.h and LoRaPhy.h;
#                       SX1276FskRegs.h (FSK mode, for davis_sx1276)
#   spirit1/            spirit1: the ST SPIRIT1 (the SPSGRF module) as a packet
#                       transmitter over an iBlockTransport (header only),
#                       Spirit1Regs.h; with davis/inc/DavisIssSender.h, a
#                       simulated Davis ISS on air
#   sx126x/             sx126x: the Semtech SX1262 / SX1268 LoRa radio over an
#                       iBlockTransport (header only), xsx126x (CMSIS-RTOS2),
#                       SX126xCmds.h
#   crypto/             radio_crypto: AES-128 (both ways), AES-CMAC, SHA-256 and
#                       HMAC-SHA256 (header only)
#   third_party/        monocypher: Monocypher 4.0.2 (C, BSD-2 / CC0), for Ed25519
#   meshcore/           meshcore: MeshCore packets, channels, adverts and a node
#                       over iLoRaRadio (Node), and xMeshNode.h (CMSIS-RTOS2 loop)
#   lorawan/            lorawan: the LoRaWAN 1.0.4 Class A MAC (LoRaWanMac),
#                       its frames (LoRaWanFrame) and regions (RegionUS915),
#                       and xLoRaWanMac.h, its CMSIS-RTOS2 loop (header)
#   test/               host tests and simulations (an RFM69, ISS stations,
#                       SX1276 and SX1262 radios sharing an air, a TTN gateway and
#                       network server)
#
# Needs itransport's sensor_transport and isensor's SensorStateMachine.
# Built on its own, this file adds itransport from ITRANSPORT_DIR and finds
# SensorStateMachine.h in ISENSOR_DIR/inc.
#
# Building and running the host tests on a PC:
#   cmake -B build -DSENSOR_FW_HARDWARE=HOST -DITRANSPORT_BUILD_WIRINGPI=OFF \
#         -DSENSOR_FW_BUILD_TESTS=ON
#   cmake --build build
#   ctest --test-dir build
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.16)
    project(iradio LANGUAGES C CXX)

    option(SENSOR_FW_BUILD_TESTS "Build the host tests (no hardware, HAL or RTOS needed)" OFF)
    if(SENSOR_FW_BUILD_TESTS)
        enable_testing()
    endif()
endif()

set(ITRANSPORT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../iTransport/itransport
    CACHE PATH "The itransport folder to build against")
set(ISENSOR_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../isensor
    CACHE PATH "The isensor folder (for SensorStateMachine.h)")

if(NOT TARGET sensor_transport)
    add_subdirectory(${ITRANSPORT_DIR} itransport)
endif()

if(NOT TARGET sensor_state_machine)
    add_library(sensor_state_machine INTERFACE)
    target_include_directories(sensor_state_machine INTERFACE ${ISENSOR_DIR}/inc)
    target_compile_features(sensor_state_machine INTERFACE cxx_std_17)
endif()

# FreeRTOS headers for hw/freertos (FreeRTOS.h, task.h, queue.h,
# stream_buffer.h and the port's portmacro.h).
set(FREERTOS_INCLUDE_DIRS "" CACHE STRING "FreeRTOS include directories, for xdavis.h")

set(IRADIO_LIB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/lib)

# --- davis_protocol ----------------------------------------------------------
add_library(davis_protocol STATIC
    rfm69/inc/RFM69Regs.h
    davis/inc/DavisProtocol.h
    davis/inc/DavisSchedule.h
    davis/inc/DavisWeather.h
    davis/inc/DavisIss.h
    davis/src/DavisProtocol.cpp
    davis/src/DavisIss.cpp
    davis/src/DavisSchedule.cpp
    davis/src/DavisWeather.cpp
)
target_include_directories(davis_protocol PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/davis/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/rfm69/inc
)
target_compile_features(davis_protocol PUBLIC cxx_std_17)
set_target_properties(davis_protocol PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${IRADIO_LIB_DIR})

# --- davis_rfm69 (header only) -------------------------------------------------
add_library(davis_rfm69 INTERFACE)
target_link_libraries(davis_rfm69 INTERFACE davis_protocol sensor_transport sensor_state_machine)

# --- xdavis_rfm69 (header only) ------------------------------------------------
add_library(xdavis_rfm69 INTERFACE)
target_include_directories(xdavis_rfm69 INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc)
if(NOT FREERTOS_INCLUDE_DIRS STREQUAL "")
    target_include_directories(xdavis_rfm69 INTERFACE ${FREERTOS_INCLUDE_DIRS})
endif()
target_link_libraries(xdavis_rfm69 INTERFACE davis_rfm69)

# --- davis_sx1276 / xdavis_sx1276 (header only) ---------------------------------
add_library(davis_sx1276 INTERFACE)
target_include_directories(davis_sx1276 INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/rfm95/inc)
target_link_libraries(davis_sx1276 INTERFACE davis_rfm69)
add_library(xdavis_sx1276 INTERFACE)
target_link_libraries(xdavis_sx1276 INTERFACE xdavis_rfm69 davis_sx1276)

# --- rfm95 (header only) --------------------------------------------------------
add_library(rfm95 INTERFACE)
target_include_directories(rfm95 INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/rfm95/inc)
target_link_libraries(rfm95 INTERFACE sensor_transport sensor_state_machine)

# --- spirit1 (header only) ------------------------------------------------------
add_library(spirit1 INTERFACE)
target_include_directories(spirit1 INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/spirit1/inc)
target_link_libraries(spirit1 INTERFACE sensor_transport sensor_state_machine)

# ST's SPIRIT1 library (spsgrf.c from STM32CubeL4's B-L475E-IOT01A SubGhz
# example, Projects/B-L475E-IOT01A/Applications/SubGhz/Common) for
# spirit1_ref_test, which runs it and spirit1 on the same simulated chip.
set(SPIRIT1_REF_DIR "" CACHE PATH "ST's SubGhz/Common folder (spsgrf.c), for spirit1_ref_test")

# --- sx126x (header only) -------------------------------------------------------
add_library(sx126x INTERFACE)
target_include_directories(sx126x INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/sx126x/inc)
target_link_libraries(sx126x INTERFACE rfm95 sensor_transport sensor_state_machine)

# --- radio_crypto (header only) -----------------------------------------------------
add_library(radio_crypto INTERFACE)
target_include_directories(radio_crypto INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/crypto/inc)
target_compile_features(radio_crypto INTERFACE cxx_std_17)

# --- monocypher (vendored C) ---------------------------------------------------------
enable_language(C)
add_library(monocypher STATIC
    third_party/monocypher/monocypher.c
    third_party/monocypher/monocypher-ed25519.c
)
target_include_directories(monocypher PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/monocypher)
set_target_properties(monocypher PROPERTIES C_STANDARD 99 ARCHIVE_OUTPUT_DIRECTORY ${IRADIO_LIB_DIR})

# --- meshcore ---------------------------------------------------------------------------
add_library(meshcore STATIC
    meshcore/inc/MeshPacket.h
    meshcore/inc/MeshCrypto.h
    meshcore/inc/MeshIdentity.h
    meshcore/inc/MeshMessages.h
    meshcore/inc/MeshNode.h
    meshcore/src/MeshPacket.cpp
    meshcore/src/MeshCrypto.cpp
    meshcore/src/MeshIdentity.cpp
    meshcore/src/MeshMessages.cpp
    meshcore/src/MeshNode.cpp
)
target_include_directories(meshcore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/meshcore/inc)
target_link_libraries(meshcore PUBLIC radio_crypto monocypher rfm95)
set_target_properties(meshcore PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${IRADIO_LIB_DIR})

# --- lorawan -------------------------------------------------------------------------
add_library(lorawan STATIC
    lorawan/inc/LoRaWanFrame.h
    lorawan/inc/LoRaWanRegion.h
    lorawan/inc/RegionUS915.h
    lorawan/inc/LoRaWanMac.h
    lorawan/src/LoRaWanFrame.cpp
    lorawan/src/RegionUS915.cpp
    lorawan/src/LoRaWanMac.cpp
)
target_include_directories(lorawan PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/lorawan/inc)
target_link_libraries(lorawan PUBLIC radio_crypto rfm95)
set_target_properties(lorawan PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${IRADIO_LIB_DIR})

# --- Host tests ------------------------------------------------------------------
if(SENSOR_FW_BUILD_TESTS)
    add_executable(davis_test test/davis_test.cpp)
    target_link_libraries(davis_test PRIVATE davis_protocol)
    add_test(NAME davis_test COMMAND davis_test)

    add_executable(davis_iss_test test/davis_iss_test.cpp)
    target_link_libraries(davis_iss_test PRIVATE davis_protocol)
    add_test(NAME davis_iss_test COMMAND davis_iss_test)

    add_executable(spirit1_test test/spirit1_test.cpp)
    target_include_directories(spirit1_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/sim)
    target_link_libraries(spirit1_test PRIVATE spirit1)
    add_test(NAME spirit1_test COMMAND spirit1_test)

    # a simulated ISS (IssSender, spirit1) heard by davis_rfm69 through a simulated air
    add_executable(davis_iss_e2e_test test/davis_iss_e2e_test.cpp)
    target_include_directories(davis_iss_e2e_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/sim)
    target_link_libraries(davis_iss_e2e_test PRIVATE davis_rfm69 spirit1)
    add_test(NAME davis_iss_e2e_test COMMAND davis_iss_e2e_test)

    if(SPIRIT1_REF_DIR)
        add_library(spirit1_st_ref STATIC ${SPIRIT1_REF_DIR}/spsgrf.c)
        target_include_directories(spirit1_st_ref PUBLIC ${SPIRIT1_REF_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/test/ref/spirit1)
        set_target_properties(spirit1_st_ref PROPERTIES C_STANDARD 11)
        target_compile_options(spirit1_st_ref PRIVATE -w)
        add_executable(spirit1_ref_test test/spirit1_ref_test.cpp)
        target_include_directories(spirit1_ref_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/sim)
        target_link_libraries(spirit1_ref_test PRIVATE spirit1 spirit1_st_ref m)
        add_test(NAME spirit1_ref_test COMMAND spirit1_ref_test)
    endif()

    add_executable(davis_rfm69_test test/davis_rfm69_test.cpp)
    target_include_directories(davis_rfm69_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/sim)
    target_link_libraries(davis_rfm69_test PRIVATE davis_rfm69)
    add_test(NAME davis_rfm69_test COMMAND davis_rfm69_test)

    # test/stub is a single threaded simulation of the FreeRTOS calls
    # xdavis_rfm69.h makes.
    add_executable(xdavis_rfm69_test test/xdavis_rfm69_test.cpp)
    target_include_directories(xdavis_rfm69_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
    )
    target_link_libraries(xdavis_rfm69_test PRIVATE davis_rfm69)
    add_test(NAME xdavis_rfm69_test COMMAND xdavis_rfm69_test)

    add_executable(davis_sx1276_test test/davis_sx1276_test.cpp)
    target_include_directories(davis_sx1276_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/sim)
    target_link_libraries(davis_sx1276_test PRIVATE davis_sx1276)
    add_test(NAME davis_sx1276_test COMMAND davis_sx1276_test)

    add_executable(xdavis_sx1276_test test/xdavis_sx1276_test.cpp)
    target_include_directories(xdavis_sx1276_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
    )
    target_link_libraries(xdavis_sx1276_test PRIVATE davis_sx1276)
    add_test(NAME xdavis_sx1276_test COMMAND xdavis_sx1276_test)

    add_executable(aes_cmac_test test/aes_cmac_test.cpp)
    target_link_libraries(aes_cmac_test PRIVATE radio_crypto)
    add_test(NAME aes_cmac_test COMMAND aes_cmac_test)

    # test/stub's cmsis_os2.h runs xrfm95's sleep and wake single threaded.
    add_executable(rfm95_test test/rfm95_test.cpp)
    target_include_directories(rfm95_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
    )
    target_link_libraries(rfm95_test PRIVATE rfm95)
    add_test(NAME rfm95_test COMMAND rfm95_test)

    add_executable(lorawan_frame_test test/lorawan_frame_test.cpp)
    target_include_directories(lorawan_frame_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/sim)
    target_link_libraries(lorawan_frame_test PRIVATE lorawan)
    add_test(NAME lorawan_frame_test COMMAND lorawan_frame_test)

    # A device and a simulated TTN gateway and network server on one air.
    add_executable(lorawan_mac_test test/lorawan_mac_test.cpp)
    target_include_directories(lorawan_mac_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
    )
    target_link_libraries(lorawan_mac_test PRIVATE lorawan)
    add_test(NAME lorawan_mac_test COMMAND lorawan_mac_test)

    add_executable(meshcore_crypto_test test/meshcore_crypto_test.cpp)
    target_link_libraries(meshcore_crypto_test PRIVATE meshcore)
    add_test(NAME meshcore_crypto_test COMMAND meshcore_crypto_test)

    add_executable(meshcore_packet_test test/meshcore_packet_test.cpp)
    target_link_libraries(meshcore_packet_test PRIVATE meshcore)
    add_test(NAME meshcore_packet_test COMMAND meshcore_packet_test)

    # Nodes, a repeater and MeshCore-made packets on one simulated air.
    add_executable(meshcore_node_test test/meshcore_node_test.cpp)
    target_include_directories(meshcore_node_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
    )
    target_link_libraries(meshcore_node_test PRIVATE meshcore)
    add_test(NAME meshcore_node_test COMMAND meshcore_node_test)

    # SX1262s on the air with SX1276s, under LoRaWAN and MeshCore too.
    add_executable(sx126x_test test/sx126x_test.cpp)
    target_include_directories(sx126x_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
    )
    target_link_libraries(sx126x_test PRIVATE sx126x lorawan meshcore)
    add_test(NAME sx126x_test COMMAND sx126x_test)

    # The RAK11310's radio path: sx126x over itransport's real
    # PicoSpiBlockTransport, over its simulated RP2040 (test/rp2040/sim).
    add_executable(sx126x_pico_test
        test/sx126x_pico_test.cpp
        ${ITRANSPORT_DIR}/test/rp2040/sim/pico_sim.cpp
        ${ITRANSPORT_DIR}/hw/rp2040/src/PicoSpiDma.cpp
        ${ITRANSPORT_DIR}/hw/rp2040/src/PicoSpiBlockTransport.cpp
    )
    target_include_directories(sx126x_pico_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/sim
        ${ITRANSPORT_DIR}/test/rp2040/sim
        ${ITRANSPORT_DIR}/hw/rp2040/inc
    )
    target_link_libraries(sx126x_pico_test PRIVATE sx126x meshcore)
    add_test(NAME sx126x_pico_test COMMAND sx126x_pico_test)
endif()
