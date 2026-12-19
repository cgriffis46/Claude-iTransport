# iVision: the vision node (a Raspberry Pi with a camera, later a Hailo
# accelerator). Phase 0 reads 1D barcodes and QR codes and sends them to
# AWS IoT Core over MQTT (README.md).
#
#   vision_core      the node's logic and plumbing: types, BarcodeFilter,
#                    BarcodeNode, FrameSlot, BarcodeJson, MqttBarcodeSink,
#                    PnmImage, PnmFileCamera. Linux (std::thread, POSIX).
#   vision_script    ScriptFilter: a customer's MicroPython program (iMicroPython)
#                    choosing which codes go on, usually by a regular expression.
#   vision_zxing     ZXingDecoder, with ZXING_DIR (ZXing-C++ 2.3 source).
#   vision_libcamera LibcameraCamera (hw/linux), when pkg-config finds
#                    libcamera (Raspberry Pi OS: libcamera-dev).
#   barcode_node     the Pi program (apps/barcode_node), with ZXING_DIR and
#                    MBEDTLS_DIR; libcamera optional (else only --images).
#
# Options:
#   ZXING_DIR             ZXing-C++ v2.3.0 source:
#                         git clone --branch v2.3.0 https://github.com/zxing-cpp/zxing-cpp
#   MBEDTLS_DIR           mbedTLS 3.6 source (TLS to AWS IoT Core)
#   INET_DIR              iNetTransport (default ../iNetTransport)
#   ITRANSPORT_DIR        itransport (default ../iTransport/itransport): linux_rtos
#   IMICROPYTHON_DIR      iMicroPython (default ../iMicroPython)
#   VISION_LIBCAMERA      ON/OFF/AUTO (default AUTO: if pkg-config finds it)
#   LIBCAMERA_VIRTUAL_DATA  libcamera's share/libcamera folder, for
#                         libcamera_virtual_test (a libcamera built with the
#                         virtual pipeline: -Dpipelines=virtual)
#   SENSOR_FW_BUILD_TESTS the host tests
#
#   cmake -S iVision -B build -DSENSOR_FW_BUILD_TESTS=ON -DZXING_DIR=<zxing-cpp> \
#         -DMBEDTLS_DIR=<mbedtls-3.6.2>
cmake_minimum_required(VERSION 3.16)
project(iVision C CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    if(NOT CMAKE_BUILD_TYPE)
        set(CMAKE_BUILD_TYPE RelWithDebInfo)
    endif()
    option(SENSOR_FW_BUILD_TESTS "Build the host tests" OFF)
    if(SENSOR_FW_BUILD_TESTS)
        enable_testing()
    endif()
endif()

find_package(Threads REQUIRED)

# --- vision_core -------------------------------------------------------------
add_library(vision_core STATIC
    src/VisionTypes.cpp
    src/BarcodeFilter.cpp
    src/BarcodeNode.cpp
    src/BarcodeJson.cpp
    src/FrameSlot.cpp
    src/MqttBarcodeSink.cpp
    src/PnmImage.cpp
    src/PnmFileCamera.cpp
    src/ImageScale.cpp
    src/DecodeBench.cpp
)
target_include_directories(vision_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc)
target_compile_features(vision_core PUBLIC cxx_std_14)
target_compile_options(vision_core PRIVATE -Wall -Wextra)
target_link_libraries(vision_core PUBLIC Threads::Threads)

# --- vision_script: a customer's MicroPython program between the node and the cloud
# iMicroPython (MicroPython's embed port, re with {m,n}, the barcode module),
# built without its own tests.
set(IMICROPYTHON_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../iMicroPython CACHE PATH "iMicroPython")
if(NOT TARGET imicropython)
    set(_vision_tests ${SENSOR_FW_BUILD_TESTS})
    set(SENSOR_FW_BUILD_TESTS OFF)
    add_subdirectory(${IMICROPYTHON_DIR} imicropython)
    set(SENSOR_FW_BUILD_TESTS ${_vision_tests})
endif()
add_library(vision_script STATIC src/ScriptFilter.cpp)
target_include_directories(vision_script PUBLIC ${IMICROPYTHON_DIR}/inc)
target_compile_options(vision_script PRIVATE -Wall -Wextra)
target_link_libraries(vision_script PUBLIC vision_core imicropython)

# --- vision_zxing --------------------------------------------------------------
set(ZXING_DIR "" CACHE PATH "ZXing-C++ v2.3.0 source tree")
if(NOT ZXING_DIR STREQUAL "")
    # The readers only (the tests' codes are drawn by other programs), static.
    set(ZXING_READERS ON CACHE BOOL "" FORCE)
    set(ZXING_WRITERS OFF CACHE STRING "" FORCE)
    set(ZXING_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(ZXING_C_API OFF CACHE BOOL "" FORCE)
    set(ZXING_UNIT_TESTS OFF CACHE BOOL "" FORCE)
    set(ZXING_BLACKBOX_TESTS OFF CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    add_subdirectory(${ZXING_DIR} zxing-cpp EXCLUDE_FROM_ALL)
    add_library(vision_zxing STATIC zxing/src/ZXingDecoder.cpp)
    target_include_directories(vision_zxing PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/zxing/inc)
    target_compile_options(vision_zxing PRIVATE -Wall -Wextra)
    target_link_libraries(vision_zxing PUBLIC vision_core ZXing::ZXing)

    # The decode bench on the PC: the Coral Dev Board Micro bench's lines,
    # and a prediction of what a 324 x 324 camera reads.
    add_executable(decode_bench_host apps/decode_bench/decode_bench_host.cpp)
    target_compile_options(decode_bench_host PRIVATE -Wall -Wextra)
    target_link_libraries(decode_bench_host PRIVATE vision_zxing)
endif()

# --- vision_libcamera ----------------------------------------------------------
set(VISION_LIBCAMERA AUTO CACHE STRING "Build LibcameraCamera: ON, OFF or AUTO")
if(NOT VISION_LIBCAMERA STREQUAL "OFF")
    find_package(PkgConfig)
    if(PkgConfig_FOUND)
        pkg_check_modules(LIBCAMERA IMPORTED_TARGET libcamera)
    endif()
    if(LIBCAMERA_FOUND)
        add_library(vision_libcamera STATIC hw/linux/src/LibcameraCamera.cpp)
        target_include_directories(vision_libcamera PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/hw/linux/inc)
        # libcamera 0.6 and later use std::span: C++20 for this file only (its
        # header names no libcamera type, so users stay at C++17).
        target_compile_features(vision_libcamera PRIVATE cxx_std_20)
        target_compile_options(vision_libcamera PRIVATE -Wall -Wextra)
        target_link_libraries(vision_libcamera PUBLIC vision_core PkgConfig::LIBCAMERA)
        message(STATUS "iVision: libcamera ${LIBCAMERA_VERSION}")
    elseif(VISION_LIBCAMERA STREQUAL "ON")
        message(FATAL_ERROR "iVision: libcamera not found by pkg-config (apt install libcamera-dev)")
    endif()
endif()

# --- barcode_node: the Pi program ------------------------------------------------
set(INET_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../iNetTransport CACHE PATH "iNetTransport")
set(ITRANSPORT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../iTransport/itransport CACHE PATH "itransport")
set(MBEDTLS_DIR "" CACHE PATH "An mbedTLS 3.6 source tree")
if(TARGET vision_zxing AND NOT MBEDTLS_DIR STREQUAL "")
    include(${INET_DIR}/tls/mbedtls.cmake)
    # The Pi has a clock: check certificates' dates too (the MCU
    # configuration can't), and take entropy from the OS.
    target_compile_definitions(mbedtls_inet PUBLIC
        "MBEDTLS_USER_CONFIG_FILE=\"vision_mbedtls_user_config.h\"")
    target_include_directories(mbedtls_inet PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/apps/barcode_node)

    # iNetTransport's MQTT and TLS client on itransport's Linux RTOS layer
    # (FreeRTOS's calls on pthreads), over the OS's sockets.
    add_library(vision_net STATIC
        ${INET_DIR}/mqtt/src/MqttClient.cpp
        ${INET_DIR}/tls/src/MbedTlsClient.cpp
        ${INET_DIR}/sockets/src/SocketNetDevice.cpp
        ${INET_DIR}/dns/src/DnsClient.cpp
        ${INET_DIR}/sntp/src/SntpClient.cpp
        ${INET_DIR}/hw/freertos/src/xNetInterface.cpp
        ${INET_DIR}/hw/freertos/src/xClient.cpp
        ${INET_DIR}/hw/freertos/src/xMqttClient.cpp
        ${ITRANSPORT_DIR}/hw/linux/rtos/src/LinuxRtos.cpp
    )
    target_include_directories(vision_net PUBLIC
        ${INET_DIR}/inc ${INET_DIR}/mqtt/inc ${INET_DIR}/tls/inc ${INET_DIR}/sockets/inc
        ${INET_DIR}/dns/inc ${INET_DIR}/sntp/inc ${INET_DIR}/hw/freertos/inc
        ${ITRANSPORT_DIR}/hw/linux/rtos/inc)
    target_compile_features(vision_net PUBLIC cxx_std_17)
    target_link_libraries(vision_net PUBLIC mbedtls_inet Threads::Threads)

    add_executable(barcode_node apps/barcode_node/main.cpp apps/barcode_node/NodeOptions.cpp)
    target_include_directories(barcode_node PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/apps/barcode_node)
    target_compile_options(barcode_node PRIVATE -Wall -Wextra)
    target_link_libraries(barcode_node PRIVATE vision_zxing vision_net vision_script)
    if(TARGET vision_libcamera)
        target_link_libraries(barcode_node PRIVATE vision_libcamera)
        target_compile_definitions(barcode_node PRIVATE VISION_HAVE_LIBCAMERA=1)
    endif()
endif()

# --- Host tests ----------------------------------------------------------------
if(SENSOR_FW_BUILD_TESTS)
    find_package(Python3 COMPONENTS Interpreter)

    add_executable(vision_core_test test/vision_core_test.cpp)
    target_link_libraries(vision_core_test PRIVATE vision_core)
    add_test(NAME vision_core_test COMMAND vision_core_test)

    add_executable(vision_script_test test/vision_script_test.cpp)
    target_include_directories(vision_script_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test)
    target_compile_options(vision_script_test PRIVATE -Wall -Wextra)
    target_link_libraries(vision_script_test PRIVATE vision_script)
    add_test(NAME vision_script_test COMMAND vision_script_test)
    set_tests_properties(vision_script_test PROPERTIES TIMEOUT 120)

    if(TARGET vision_zxing)
        # Codes drawn by other programs (test/images, see make_images.py)
        # and by ZXing's writer, at sizes, blur, noise and turns.
        add_executable(zxing_decoder_test test/zxing_decoder_test.cpp)
        target_compile_definitions(zxing_decoder_test PRIVATE
            VISION_TEST_IMAGES="${CMAKE_CURRENT_SOURCE_DIR}/test/images")
        target_link_libraries(zxing_decoder_test PRIVATE vision_zxing)
        add_test(NAME zxing_decoder_test COMMAND zxing_decoder_test)
        set_tests_properties(zxing_decoder_test PROPERTIES TIMEOUT 600)
    endif()

    if(TARGET decode_bench_host)
        # Fails on a misread or a read out of nothing; missed codes are the
        # bench's findings, not failures.
        add_test(NAME decode_bench_host_324
            COMMAND decode_bench_host --images ${CMAKE_CURRENT_SOURCE_DIR}/test/images --repeats 1)
        add_test(NAME decode_bench_host_324_fast
            COMMAND decode_bench_host --images ${CMAKE_CURRENT_SOURCE_DIR}/test/images --repeats 1 --fast)
    endif()

    if(TARGET vision_libcamera AND TARGET vision_zxing)
        set(LIBCAMERA_VIRTUAL_DATA "" CACHE PATH
            "share/libcamera of a libcamera built with the virtual pipeline")
        if(NOT LIBCAMERA_VIRTUAL_DATA STREQUAL "")
            add_executable(libcamera_virtual_test test/libcamera_virtual_test.cpp)
            target_compile_definitions(libcamera_virtual_test PRIVATE
                VISION_TEST_IMAGES="${CMAKE_CURRENT_SOURCE_DIR}/test/images"
                LIBCAMERA_VIRTUAL_DATA="${LIBCAMERA_VIRTUAL_DATA}")
            target_link_libraries(libcamera_virtual_test PRIVATE vision_libcamera vision_zxing)
            # In a container without media devices or a dma-buf provider the
            # wrapper runs it in a mount namespace and preloads a stand-in for
            # /dev/udmabuf (test/udmabuf_shim.c); on a Pi it runs as it is.
            add_library(udmabuf_shim MODULE test/udmabuf_shim.c)
            target_link_libraries(udmabuf_shim PRIVATE ${CMAKE_DL_LIBS})
            add_test(NAME libcamera_virtual_test
                COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_libcamera_virtual.sh
                        $<TARGET_FILE:libcamera_virtual_test> $<TARGET_FILE:udmabuf_shim>)
            set_tests_properties(libcamera_virtual_test PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
        endif()
    endif()

    # barcode_node end to end: still images in, JSON out through mosquitto
    # with mutual TLS (needs mosquitto, mosquitto_sub and openssl).
    if(TARGET barcode_node AND Python3_FOUND)
        add_test(NAME barcode_node_mqtt_test
            COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/test/barcode_node_mqtt_test.py
                    $<TARGET_FILE:barcode_node> ${CMAKE_CURRENT_SOURCE_DIR}/test/images)
        set_tests_properties(barcode_node_mqtt_test PROPERTIES TIMEOUT 300 RUN_SERIAL TRUE)
        # --script: a customer's MicroPython program choosing the reads.
        add_test(NAME barcode_node_script_test
            COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/test/barcode_node_script_test.py
                    $<TARGET_FILE:barcode_node> ${CMAKE_CURRENT_SOURCE_DIR}/test/images
                    ${CMAKE_CURRENT_SOURCE_DIR}/test/scripts)
        set_tests_properties(barcode_node_script_test PROPERTIES TIMEOUT 120)
    endif()
endif()
