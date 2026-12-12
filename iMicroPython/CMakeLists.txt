# iMicroPython: MicroPython (v1.24.1's embed port) as an interpreter for
# user programs, precompiled to .mpy, run in one RTOS thread; the PLC's tags
# through the `plc` module.
#
#   cmake -S iMicroPython -B build -DSENSOR_FW_BUILD_TESTS=ON
#   cmake --build build && ctest --test-dir build
#
# third_party/micropython_embed is generated (tools/gen_embed.sh) from
# MicroPython with port/mpconfigport.h and modules/plc; its port/*.c are
# replaced by src/upy_port.c.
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
        modules/plc/modplc.c
        src/upy_port.c
        src/MpRunner.cpp)
    target_include_directories(imicropython
        PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc ${IDISPLAY_DIR}/hmi/inc
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/port ${UPY_EMBED})
    set_source_files_properties(${UPY_PY_SOURCES} ${UPY_EMBED}/shared/runtime/gchelper_generic.c
        PROPERTIES COMPILE_OPTIONS "-w")
    set_source_files_properties(modules/plc/modplc.c src/upy_port.c
        PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Wno-unused-parameter")
    set_property(TARGET imicropython PROPERTY C_STANDARD 99)
    target_compile_features(imicropython PUBLIC cxx_std_14)
    set_target_properties(imicropython PROPERTIES
        ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/lib)
    target_link_libraries(imicropython PUBLIC m)
endif()

if(SENSOR_FW_BUILD_TESTS AND NOT TARGET upy_test)
    find_package(Threads REQUIRED)
    add_executable(upy_test test/upy_test.cpp)
    target_link_libraries(upy_test PRIVATE imicropython Threads::Threads)
    target_compile_options(upy_test PRIVATE -Wall -Wextra)
    add_test(NAME upy_test COMMAND upy_test)
    set_tests_properties(upy_test PROPERTIES TIMEOUT 60)
endif()
