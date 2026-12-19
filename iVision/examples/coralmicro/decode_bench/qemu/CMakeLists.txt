# The QEMU check of the Coral decode bench's code (run_qemu_check.sh runs it).
cmake_minimum_required(VERSION 3.18)
project(decode_bench_qemu C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
set(ZXING_DIR "" CACHE PATH "ZXing-C++ v2.3.0 source tree")
get_filename_component(BENCH_DIR ${CMAKE_CURRENT_SOURCE_DIR}/.. ABSOLUTE)
get_filename_component(IVISION_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../../.. ABSOLUTE)

# ZXing exactly as the Coral build has it (../CMakeLists.txt).
set(ZXING_READERS ON CACHE BOOL "" FORCE)
set(ZXING_WRITERS OFF CACHE STRING "" FORCE)
set(ZXING_EXAMPLES OFF CACHE BOOL "" FORCE)
set(ZXING_C_API OFF CACHE BOOL "" FORCE)
set(ZXING_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(ZXING_BLACKBOX_TESTS OFF CACHE BOOL "" FORCE)
set(ZXING_PYTHON_MODULE OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
add_subdirectory(${ZXING_DIR} zxing-cpp EXCLUDE_FROM_ALL)
# ZXing turns position-independent code on (for its shared library builds):
# on an MCU that only puts every global access through a GOT.
set_target_properties(ZXing PROPERTIES POSITION_INDEPENDENT_CODE OFF)
target_compile_definitions(ZXing PRIVATE NDEBUG)
target_compile_options(ZXing PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fexceptions -frtti -include ${BENCH_DIR}/zxing_single_thread_once.h>)

# C++ exceptions. Coral links with --specs=nano.specs, and newlib-nano's
# libstdc++_nano/libsupc++_nano are built without exceptions: their
# __cxa_throw has no unwind table entry, so the first throw anywhere ends in
# std::terminate() (seen under QEMU with xPack GCC 10.3.1 and 9.3.1). The
# exception runtime comes from the full libsupc++ instead, named by its path
# (nano.specs swaps "-lsupc++" for the nano one); the C library stays newlib-
# nano. zxing_exception_check.h checks at start that throwing works.
execute_process(
    COMMAND ${CMAKE_CXX_COMPILER} -mcpu=cortex-m7 -mfloat-abi=hard -mfpu=fpv5-d16 -mthumb --specs=nano.specs -print-file-name=libsupc++.a
    OUTPUT_VARIABLE FULL_LIBSUPCXX OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT EXISTS "${FULL_LIBSUPCXX}")
    message(FATAL_ERROR "no full libsupc++.a for the M7 in this toolchain (got '${FULL_LIBSUPCXX}')")
endif()
message(STATUS "C++ exception runtime: ${FULL_LIBSUPCXX}")

add_executable(bench_qemu
    bench_qemu.cpp
    startup.c
    ${IVISION_DIR}/src/VisionTypes.cpp
    ${IVISION_DIR}/src/ImageScale.cpp
    ${IVISION_DIR}/src/DecodeBench.cpp
    ${IVISION_DIR}/src/PnmImage.cpp
    ${IVISION_DIR}/zxing/src/ZXingDecoder.cpp)
target_include_directories(bench_qemu PRIVATE ${IVISION_DIR}/inc ${IVISION_DIR}/zxing/inc ${BENCH_DIR}
    ${ZXING_DIR}/core/src)
target_compile_definitions(bench_qemu PRIVATE BENCH_IMAGES_DIR="${IVISION_DIR}/test/images")
target_compile_options(bench_qemu PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fexceptions>)
target_link_options(bench_qemu PRIVATE -T${CMAKE_CURRENT_SOURCE_DIR}/mps2_an500.ld)
target_link_libraries(bench_qemu PRIVATE ZXing ${FULL_LIBSUPCXX})
