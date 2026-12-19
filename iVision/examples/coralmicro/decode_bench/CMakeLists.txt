# iVision's decode bench for the Coral Dev Board Micro: an out-of-tree
# coralmicro application (README.md has the steps).
#
#   cmake -S iVision/examples/coralmicro/decode_bench -B build-coral \
#         -DCORALMICRO_DIR=<coralmicro checkout, with its submodules> \
#         -DZXING_DIR=<zxing-cpp v2.3.0>
#   cmake --build build-coral -j
#   python3 <coralmicro>/scripts/flashtool.py --build_dir build-coral --elf_path build-coral/decode_bench
cmake_minimum_required(VERSION 3.18)

set(CORALMICRO_DIR "" CACHE PATH "coralmicro checkout (github.com/google-coral/coralmicro, with submodules)")
set(ZXING_DIR "" CACHE PATH "ZXing-C++ v2.3.0 source tree")
if(CORALMICRO_DIR STREQUAL "" OR ZXING_DIR STREQUAL "")
    message(FATAL_ERROR "give -DCORALMICRO_DIR=<coralmicro> and -DZXING_DIR=<zxing-cpp v2.3.0>")
endif()

# Coral's toolchain file (Arm GCC 9-2020-q2, fetched into the coralmicro
# tree on first use) must be set before project().
set(CMAKE_TOOLCHAIN_FILE ${CORALMICRO_DIR}/cmake/toolchain-arm-none-eabi-gcc.cmake)
project(ivision_decode_bench C CXX ASM)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_subdirectory(${CORALMICRO_DIR} coralmicro)

get_filename_component(IVISION_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../.. ABSOLUTE)

# --- ZXing-C++, the readers only, with exceptions ------------------------------
# Coral builds C++ with -fno-exceptions; ZXing-C++ 2.3 throws and catches its
# own while decoding (QRDecoder.cpp catches BitSource's std::out_of_range and
# its FormatErrors), so it is built with -fexceptions (given after Coral's
# flag, so it wins). newlib-nano's libstdc++ still has the unwinder. Its
# PDF417 reader uses dynamic_cast, so RTTI is on for ZXing too (MultiFormatReader
# links every reader; the formats asked for decide what runs).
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
# NDEBUG: Coral's Release flags (-g -Os) don't define it, and without it
# ZXing's HybridBinarizer writes debug images through std::ofstream.
target_compile_definitions(ZXing PRIVATE NDEBUG)
target_compile_options(ZXing PRIVATE ${CM7_C_FLAGS} -Wno-psabi
    $<$<COMPILE_LANGUAGE:CXX>:-fexceptions -frtti -include ${CMAKE_CURRENT_SOURCE_DIR}/zxing_single_thread_once.h>)

# C++ exceptions. Coral links with --specs=nano.specs, and newlib-nano's
# libstdc++_nano/libsupc++_nano are built without exceptions: their
# __cxa_throw has no unwind table entry, so the first throw anywhere ends in
# std::terminate() (seen under QEMU with xPack GCC 10.3.1 and 9.3.1). The
# exception runtime comes from the full libsupc++ instead, named by its path
# (nano.specs swaps "-lsupc++" for the nano one); the C library stays newlib-
# nano. zxing_exception_check.h checks at start that throwing works.
execute_process(
    COMMAND ${CMAKE_CXX_COMPILER} ${CM7_C_FLAGS} -mthumb --specs=nano.specs -print-file-name=libsupc++.a
    OUTPUT_VARIABLE FULL_LIBSUPCXX OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT EXISTS "${FULL_LIBSUPCXX}")
    message(FATAL_ERROR "no full libsupc++.a for the M7 in this toolchain (got '${FULL_LIBSUPCXX}')")
endif()
message(STATUS "C++ exception runtime: ${FULL_LIBSUPCXX}")

# --- the bench -----------------------------------------------------------------
# The images go onto the board's filesystem as /ivision/... : flashtool reads
# a "<library>.data" list (source relative to the build folder > path on the
# board) for each library the program links, found by its "<library>.libs".
set(BENCH_IMAGES ean13.pgm upca.pgm ean8.pgm code128.pgm code39.pgm itf.pgm qr.pgm qr_utf8.pgm expected.txt)
set(BENCH_DATA "")
foreach(f ${BENCH_IMAGES})
    configure_file(${IVISION_DIR}/test/images/${f} ${CMAKE_BINARY_DIR}/ivision/${f} COPYONLY)
    list(APPEND BENCH_DATA "ivision/${f}>/ivision/${f}")
endforeach()
list(JOIN BENCH_DATA ";" BENCH_DATA_TEXT)
add_library(ivision_bench_images INTERFACE)
file(WRITE ${CMAKE_BINARY_DIR}/ivision_bench_images.libs "")
file(WRITE ${CMAKE_BINARY_DIR}/ivision_bench_images.data "${BENCH_DATA_TEXT}")

add_executable_m7(decode_bench
    decode_bench.cc
    ${IVISION_DIR}/src/VisionTypes.cpp
    ${IVISION_DIR}/src/ImageScale.cpp
    ${IVISION_DIR}/src/DecodeBench.cpp
    ${IVISION_DIR}/src/PnmImage.cpp
    ${IVISION_DIR}/zxing/src/ZXingDecoder.cpp
    LINKER_SCRIPT ${CMAKE_CURRENT_SOURCE_DIR}/decode_bench_cm7_ram.ld
)
# coralmicro names its headers from its root ("libs/base/led.h").
target_include_directories(decode_bench PRIVATE ${IVISION_DIR}/inc ${IVISION_DIR}/zxing/inc ${CORALMICRO_DIR}
    ${ZXING_DIR}/core/src)
target_compile_options(decode_bench PRIVATE -fexceptions)
target_link_libraries(decode_bench
    libs_base-m7_freertos
    ZXing
    ${FULL_LIBSUPCXX}
    ivision_bench_images
)
