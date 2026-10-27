# rain: the tipping-bucket rain gauge. See iWeather/CMakeLists.txt and
# rain/README.md. Added by iWeather/CMakeLists.txt.

# --- weather_rain ----------------------------------------------------------------
add_library(weather_rain STATIC
    inc/RainTipCounter.h
    inc/RainRate.h
    inc/RainTimeBase.h
    inc/iRainStore.h
    inc/RainLog.h
    inc/RainLogBatcher.h
    inc/RainMessages.h
    inc/RainReportScheduler.h
    inc/RainAccumulator.h
    src/RainLog.cpp
    src/RainMessages.cpp
    src/RainAccumulator.cpp
)
target_include_directories(weather_rain PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${ISENSOR_DIR}/inc
)
target_compile_features(weather_rain PUBLIC cxx_std_17)
set_target_properties(weather_rain PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${IWEATHER_LIB_DIR})

# --- xrain_logger (header only, native FreeRTOS) -------------------------------------
add_library(xrain_logger INTERFACE)
target_include_directories(xrain_logger INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc)
if(NOT FREERTOS_INCLUDE_DIRS STREQUAL "")
    target_include_directories(xrain_logger INTERFACE ${FREERTOS_INCLUDE_DIRS})
endif()
target_link_libraries(xrain_logger INTERFACE weather_rain)

# --- weather_rain_littlefs: the log on LittleFS on SPI NOR ---------------------------------
# iNetTransport's LittleFsNor and SpiNorFlash are compiled in here
# (they need only headers from iNetTransport and itransport), so this
# module doesn't pull in iNetTransport's whole build.
if(NOT LITTLEFS_DIR STREQUAL "")
    add_library(littlefs_rain STATIC ${LITTLEFS_DIR}/lfs.c ${LITTLEFS_DIR}/lfs_util.c)
    target_include_directories(littlefs_rain PUBLIC ${LITTLEFS_DIR})
    target_compile_definitions(littlefs_rain PUBLIC LFS_NO_MALLOC)
    set_target_properties(littlefs_rain PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${IWEATHER_LIB_DIR})

    add_library(weather_rain_littlefs STATIC
        storage/inc/LittleFsRainStore.h
        storage/src/LittleFsRainStore.cpp
        ${INET_DIR}/storage/src/SpiNorFlash.cpp
        ${INET_DIR}/storage/src/LittleFsNor.cpp
    )
    target_include_directories(weather_rain_littlefs PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/storage/inc
        ${INET_DIR}/storage/inc
        ${INET_DIR}/inc
        ${ITRANSPORT_DIR}/inc
    )
    target_link_libraries(weather_rain_littlefs PUBLIC weather_rain littlefs_rain)
    set_target_properties(weather_rain_littlefs PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${IWEATHER_LIB_DIR})
endif()

# --- host tests ------------------------------------------------------------------------
if(SENSOR_FW_BUILD_TESTS)
    add_executable(rain_core_test test/rain_core_test.cpp)
    target_link_libraries(rain_core_test PRIVATE weather_rain)
    add_test(NAME rain_core_test COMMAND rain_core_test)

    add_executable(rain_log_test test/rain_log_test.cpp)
    target_include_directories(rain_log_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test)
    target_link_libraries(rain_log_test PRIVATE weather_rain)
    add_test(NAME rain_log_test COMMAND rain_log_test)

    add_executable(rain_accumulator_test test/rain_accumulator_test.cpp)
    target_link_libraries(rain_accumulator_test PRIVATE weather_rain)
    add_test(NAME rain_accumulator_test COMMAND rain_accumulator_test)

    # xRainLogger on a single threaded FreeRTOS stand-in.
    add_executable(xrain_logger_test test/xrain_logger_test.cpp)
    target_include_directories(xrain_logger_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
        ${CMAKE_CURRENT_SOURCE_DIR}/test
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc)
    target_link_libraries(xrain_logger_test PRIVATE weather_rain)
    add_test(NAME xrain_logger_test COMMAND xrain_logger_test)

    if(TARGET weather_rain_littlefs)
        add_executable(rain_log_lfs_test test/rain_log_test.cpp)
        target_compile_definitions(rain_log_lfs_test PRIVATE RAIN_HAVE_LITTLEFS)
        target_include_directories(rain_log_lfs_test PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/test
            ${INET_DIR}/test/sim)
        target_link_libraries(rain_log_lfs_test PRIVATE weather_rain_littlefs)
        add_test(NAME rain_log_lfs_test COMMAND rain_log_lfs_test)
    endif()

    # A loop that never waits shows as a failure, not a hang.
    foreach(t rain_core_test rain_log_test rain_accumulator_test xrain_logger_test rain_log_lfs_test)
        if(TEST ${t})
            set_tests_properties(${t} PROPERTIES TIMEOUT 60)
        endif()
    endforeach()
endif()
