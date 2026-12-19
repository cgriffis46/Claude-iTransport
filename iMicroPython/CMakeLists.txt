# iMicroPython: MicroPython (v1.24.1's embed port) as an interpreter for
# user programs, precompiled to .mpy, run in one RTOS thread; the PLC's tags
# through the `plc` module.
#
#   cmake -S iMicroPython -B build -DSENSOR_FW_BUILD_TESTS=ON
#   cmake --build build && ctest --test-dir build
#
# third_party/micropython_embed is generated (tools/gen_embed.sh) from
# MicroPython with port/mpconfigport.h, modules/plc and modules/barcode, plus
# re (extmod/modre.c, lib/re1.5) with our patch; its port/*.c are replaced by
# src/upy_port.c.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.16)
    project(imicropython LANGUAGES C CXX)
    option(SENSOR_FW_BUILD_TESTS "Build the host tests" OFF)
    if(SENSOR_FW_BUILD_TESTS)
        enable_testing()
    endif()
endif()

set(IDISPLAY_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../iDisplay CACHE PATH "The iDisplay folder (hmi/inc/iTagSource.h)")
set(UPY_EMBED ${CMAKE_CURRENT_SOURCE_DIR}/third_party/micropython_embed)

if(NOT TARGET imicropython)
    file(GLOB UPY_PY_SOURCES ${UPY_EMBED}/py/*.c)
    add_library(imicropython STATIC
        ${UPY_PY_SOURCES}
        ${UPY_EMBED}/shared/runtime/gchelper_generic.c
        ${UPY_EMBED}/extmod/modre.c
        modules/plc/modplc.c
        modules/barcode/modbarcode.c
        src/upy_port.c
        src/upy_re.c
        src/upy_re_expand.c
        src/MpRunner.cpp
        src/ProgramConsole.cpp)
    target_include_directories(imicropython
        PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc ${IDISPLAY_DIR}/hmi/inc ${IDISPLAY_DIR}/terminal/inc
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/port ${UPY_EMBED})
    set_source_files_properties(${UPY_PY_SOURCES} ${UPY_EMBED}/shared/runtime/gchelper_generic.c
        ${UPY_EMBED}/extmod/modre.c
        PROPERTIES COMPILE_OPTIONS "-w")
    set_source_files_properties(modules/plc/modplc.c modules/barcode/modbarcode.c src/upy_port.c src/upy_re.c
        src/upy_re_expand.c
        PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Wno-unused-parameter")
    set_property(TARGET imicropython PROPERTY C_STANDARD 99)
    target_compile_features(imicropython PUBLIC cxx_std_14)
    set_target_properties(imicropython PROPERTIES
        ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/lib)
    target_link_libraries(imicropython PUBLIC m)
endif()

# The program thread (CMSIS-RTOS2): hw/freertos/src/xMpThread.cpp, compiled
# by the application with its cmsis_os2.h on the path (CMSIS_RTOS_INCLUDE_DIR
# here, if given).
set(CMSIS_RTOS_INCLUDE_DIR "" CACHE PATH "The folder with cmsis_os2.h, for imicropython_rtos")
if(CMSIS_RTOS_INCLUDE_DIR AND NOT TARGET imicropython_rtos)
    add_library(imicropython_rtos STATIC hw/freertos/src/xMpThread.cpp)
    target_include_directories(imicropython_rtos PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc ${CMSIS_RTOS_INCLUDE_DIR})
    target_link_libraries(imicropython_rtos PUBLIC imicropython)
    set_target_properties(imicropython_rtos PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/lib)
endif()

# Programs on LittleFS (storage/): iNetTransport's LittleFsNor and LittleFS.
set(INET_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../iNetTransport CACHE PATH "The iNetTransport folder (storage/LittleFsNor)")
set(LITTLEFS_DIR "" CACHE PATH "LittleFS v2.9 source, for imicropython_lfs")
if(LITTLEFS_DIR AND NOT TARGET imicropython_lfs)
    add_library(imicropython_lfs STATIC
        storage/src/LittleFsProgramStore.cpp
        ${INET_DIR}/storage/src/LittleFsNor.cpp
        ${LITTLEFS_DIR}/lfs.c ${LITTLEFS_DIR}/lfs_util.c)
    target_include_directories(imicropython_lfs PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/storage/inc
        ${INET_DIR}/storage/inc ${INET_DIR}/inc ${LITTLEFS_DIR})
    target_compile_definitions(imicropython_lfs PUBLIC LFS_NO_MALLOC)
    set_source_files_properties(${LITTLEFS_DIR}/lfs.c ${LITTLEFS_DIR}/lfs_util.c PROPERTIES COMPILE_OPTIONS "-w")
    target_link_libraries(imicropython_lfs PUBLIC imicropython)
    set_target_properties(imicropython_lfs PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/lib)
endif()

if(SENSOR_FW_BUILD_TESTS AND NOT TARGET upy_thread_test)
    find_package(Threads REQUIRED)
    # The thread on a stand-in CMSIS-RTOS2 of std::threads.
    add_executable(upy_thread_test test/upy_thread_test.cpp hw/freertos/src/xMpThread.cpp)
    target_include_directories(upy_thread_test PRIVATE test test/stub hw/freertos/inc)
    target_link_libraries(upy_thread_test PRIVATE imicropython Threads::Threads)
    target_compile_options(upy_thread_test PRIVATE -Wall -Wextra)
    add_test(NAME upy_thread_test COMMAND upy_thread_test)
    set_tests_properties(upy_thread_test PROPERTIES TIMEOUT 120)
    if(TARGET imicropython_lfs)
        add_executable(upy_lfs_test test/upy_lfs_test.cpp ${INET_DIR}/storage/src/QspiNorFlash.cpp
            hw/freertos/src/xMpThread.cpp)
        target_include_directories(upy_lfs_test PRIVATE test test/stub hw/freertos/inc ${INET_DIR}/test/sim)
        target_link_libraries(upy_lfs_test PRIVATE imicropython_lfs Threads::Threads)
        target_compile_options(upy_lfs_test PRIVATE -Wall -Wextra)
        add_test(NAME upy_lfs_test COMMAND upy_lfs_test)
        set_tests_properties(upy_lfs_test PROPERTIES TIMEOUT 300)
    endif()
endif()

if(SENSOR_FW_BUILD_TESTS AND NOT TARGET upy_test)
    find_package(Threads REQUIRED)
    add_executable(upy_test test/upy_test.cpp)
    target_link_libraries(upy_test PRIVATE imicropython Threads::Threads)
    target_compile_options(upy_test PRIVATE -Wall -Wextra)
    add_test(NAME upy_test COMMAND upy_test)
    set_tests_properties(upy_test PROPERTIES TIMEOUT 60)

    # re as built here against CPython's re: random patterns and subjects.
    add_executable(re_check_host test/re_check_host.cpp)
    target_link_libraries(re_check_host PRIVATE imicropython)
    target_compile_options(re_check_host PRIVATE -Wall -Wextra)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_FOUND)
        add_test(NAME re_check COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/test/re_check.py
                 $<TARGET_FILE:re_check_host>)
        set_tests_properties(re_check PROPERTIES TIMEOUT 300)
    endif()
endif()
