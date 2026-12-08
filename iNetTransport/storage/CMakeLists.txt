# storage: where the web server's files live when they can be changed
# without new firmware.
#
#   SpiNorFlash        a SPI NOR flash chip (W25Q, MX25L, IS25LP, SST26...)
#                      over itransport's iBlockTransport: JEDEC ID, size,
#                      3- or 4-byte addressing, unprotecting, read,
#                      program, 4 KB erase. Always built (inet_spinor).
#   QspiNorFlash       the same over a quad SPI controller (iQspiBus): the
#                      B-L475E-IOT01A's MX25R6435F, quad reads and
#                      programs, high-performance mode; in inet_spinor.
#                      Both are iNorFlash. hw/stm32's Stm32QspiBus is the
#                      STM32 QUADSPI side (compiled by the application).
#   LittleFsNor        LittleFS on it, with static buffers (LFS_NO_MALLOC);
#   LittleFsBlob       one small file saved whole and atomically (.new +
#                      rename, CRC-32): settings, iAuth's user table
#                      (LittleFsUserStore.h); with LITTLEFS_DIR.
#   HttpLittleFsFiles  its files served (HttpFileSource) and uploaded
#                      (HttpFileStore), and a log's files (iLogStore).
#                      With LITTLEFS_DIR (inet_littlefs).
#   iBlobStore         one blob kept whole (load, save, erase), all or
#                      nothing: PLCTransport's retained tags.
#   SpiFram            an SPI FRAM (MB85RS, FM25V) as an iNvRam (byte-
#                      addressable, no erase); NvRamBlobStore an iBlobStore
#                      in two slots on one. In inet_spinor.
#   LittleFsBlobStore  an iBlobStore as a file on LittleFS (a temporary file
#                      renamed over it); in inet_littlefs.
#   CsvDayLog          a data log in daily CSV files on an iLogStore,
#                      oldest removed when space runs low; in inet_spinor.
#   HttpFatFsFiles     the same on FatFs, for an SD card. The application
#                      builds FatFs (CubeMX's FATFS middleware, its
#                      ffconf.h, its diskio for the card); this is just
#                      the one source file to add to it. With FATFS_DIR,
#                      the host test builds FatFs itself, with
#                      test/fatfs/ffconf.h and a RAM disk.
#
# Added by iNetTransport/CMakeLists.txt.
#   LITTLEFS_DIR: git clone --branch v2.9.3 https://github.com/littlefs-project/littlefs
#   FATFS_DIR:    git clone https://github.com/STMicroelectronics/stm32_mw_fatfs
#                 (R0.15, as CubeMX ships it; or elm-chan's ff15)
add_library(inet_spinor STATIC
    inc/iNorFlash.h
    inc/iQspiBus.h
    inc/SpiNorFlash.h
    inc/QspiNorFlash.h
    inc/iLogStore.h
    inc/CsvDayLog.h
    inc/iBlobStore.h
    inc/iNvRam.h
    inc/SpiFram.h
    inc/NvRamBlobStore.h
    src/SpiFram.cpp
    src/NvRamBlobStore.cpp
    src/SpiNorFlash.cpp
    src/QspiNorFlash.cpp
    src/CsvDayLog.cpp
)
target_include_directories(inet_spinor PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc)
target_link_libraries(inet_spinor PUBLIC sensor_transport inet_core inet_http)   # inet_http: HttpDate
target_compile_features(inet_spinor PUBLIC cxx_std_17)
set_target_properties(inet_spinor PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${INET_LIB_DIR})

set(LITTLEFS_DIR "" CACHE PATH "A LittleFS source tree (2.9 or later), for LittleFsNor")
set(STM32L4_HAL_DIR "" CACHE PATH "ST's stm32l4xx_hal_driver, for QspiNorFlash_hal_test")
set(FATFS_DIR "" CACHE PATH "A FatFs R0.15 source tree, for HttpFatFs_test")

if(NOT LITTLEFS_DIR STREQUAL "")
    enable_language(C)
    add_library(littlefs_inet STATIC ${LITTLEFS_DIR}/lfs.c ${LITTLEFS_DIR}/lfs_util.c)
    target_include_directories(littlefs_inet PUBLIC ${LITTLEFS_DIR})
    target_compile_definitions(littlefs_inet PUBLIC LFS_NO_MALLOC)
    set_target_properties(littlefs_inet PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${INET_LIB_DIR})

    add_library(inet_littlefs STATIC
        inc/LittleFsNor.h
        inc/HttpLittleFsFiles.h
        inc/LittleFsBlob.h
        inc/LittleFsBlobStore.h
        inc/LittleFsUserStore.h
        src/LittleFsNor.cpp
        src/HttpLittleFsFiles.cpp
        src/LittleFsBlob.cpp
        src/LittleFsBlobStore.cpp
    )
    target_link_libraries(inet_littlefs PUBLIC inet_spinor littlefs_inet inet_http)
    set_target_properties(inet_littlefs PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${INET_LIB_DIR})

    if(SENSOR_FW_BUILD_TESTS)
        find_package(Threads REQUIRED)
        add_executable(SpiNorFlash_test test/SpiNorFlash_test.cpp)
        target_include_directories(SpiNorFlash_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../test/sim)
        target_link_libraries(SpiNorFlash_test PRIVATE inet_littlefs Threads::Threads)
        add_test(NAME SpiNorFlash_test COMMAND SpiNorFlash_test)

        add_executable(QspiNorFlash_test test/QspiNorFlash_test.cpp)
        target_include_directories(QspiNorFlash_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../test/sim)
        target_link_libraries(QspiNorFlash_test PRIVATE inet_littlefs)
        add_test(NAME QspiNorFlash_test COMMAND QspiNorFlash_test)

        add_executable(CsvDayLog_test test/CsvDayLog_test.cpp)
        target_include_directories(CsvDayLog_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../test/sim)
        target_link_libraries(CsvDayLog_test PRIVATE inet_littlefs)
        add_test(NAME CsvDayLog_test COMMAND CsvDayLog_test)
        set_tests_properties(CsvDayLog_test PROPERTIES TIMEOUT 300)

        add_executable(LittleFsBlob_test test/LittleFsBlob_test.cpp)
        target_include_directories(LittleFsBlob_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../test/sim)
        target_link_libraries(LittleFsBlob_test PRIVATE inet_littlefs)
        add_test(NAME LittleFsBlob_test COMMAND LittleFsBlob_test)
        set_tests_properties(LittleFsBlob_test PROPERTIES TIMEOUT 300)
        add_executable(BlobStore_test test/BlobStore_test.cpp)
        target_include_directories(BlobStore_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../test/sim)
        target_link_libraries(BlobStore_test PRIVATE inet_littlefs)
        add_test(NAME BlobStore_test COMMAND BlobStore_test)
        set_tests_properties(BlobStore_test PROPERTIES TIMEOUT 300)

        # Stm32QspiBus on ST's real HAL QSPI driver over a simulated QUADSPI
        # whose registers are trapped (SIGSEGV + single step): x86-64 Linux
        # only, and never under a sanitizer.
        #   STM32L4_HAL_DIR: git clone https://github.com/STMicroelectronics/stm32l4xx_hal_driver
        if(NOT STM32L4_HAL_DIR STREQUAL "" AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
           AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
            if(NOT EXISTS ${STM32L4_HAL_DIR}/Src/stm32l4xx_hal_qspi.c)
                message(FATAL_ERROR "STM32L4_HAL_DIR: no Src/stm32l4xx_hal_qspi.c under ${STM32L4_HAL_DIR}")
            endif()
            add_library(stm32l4_hal_qspi_host STATIC ${STM32L4_HAL_DIR}/Src/stm32l4xx_hal_qspi.c)
            target_include_directories(stm32l4_hal_qspi_host PUBLIC
                ${CMAKE_CURRENT_SOURCE_DIR}/test/stm32 ${STM32L4_HAL_DIR}/Inc)
            target_compile_options(stm32l4_hal_qspi_host PRIVATE -w)   # ST's DMA pointer casts
            add_executable(QspiNorFlash_hal_test
                test/QspiNorFlash_hal_test.cpp
                test/stm32/SimQuadSpi.cpp
                ${CMAKE_CURRENT_SOURCE_DIR}/../hw/stm32/src/Stm32QspiBus.cpp
                ${CMAKE_CURRENT_SOURCE_DIR}/../hw/stm32/src/Stm32QspiItCallbacks.cpp
            )
            target_include_directories(QspiNorFlash_hal_test PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}/../hw/stm32/inc ${CMAKE_CURRENT_SOURCE_DIR}/../test/sim)
            target_link_libraries(QspiNorFlash_hal_test PRIVATE stm32l4_hal_qspi_host inet_littlefs)
            add_test(NAME QspiNorFlash_hal_test COMMAND QspiNorFlash_hal_test)
        endif()
    endif()
endif()

if(SENSOR_FW_BUILD_TESTS AND NOT FATFS_DIR STREQUAL "")
    enable_language(C)
    find_package(Threads REQUIRED)
    set(FATFS_SRC ${FATFS_DIR}/source)
    if(NOT EXISTS ${FATFS_SRC}/ff.c)
        set(FATFS_SRC ${FATFS_DIR})
    endif()
    add_library(fatfs_host STATIC ${FATFS_SRC}/ff.c ${FATFS_SRC}/ffunicode.c test/fatfs/RamDisk.cpp)
    target_include_directories(fatfs_host PUBLIC ${FATFS_SRC} ${CMAKE_CURRENT_SOURCE_DIR}/test/fatfs)

    add_executable(HttpFatFs_test test/HttpFatFs_test.cpp src/HttpFatFsFiles.cpp)
    target_include_directories(HttpFatFs_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/inc)
    target_link_libraries(HttpFatFs_test PRIVATE fatfs_host inet_core inet_http Threads::Threads)
    add_test(NAME HttpFatFs_test COMMAND HttpFatFs_test)
endif()
