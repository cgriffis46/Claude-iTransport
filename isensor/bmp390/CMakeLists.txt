# bmp390: sensor driver (BMP390 and BMP388), a class template over its transport.
#   inc/bmp390.h  the class, for any transport, run from your own loop
#   src/bmp390.tpp  its member definitions, included by inc/bmp390.h
#   inc/xbmp390.h  the same driver in its own CMSIS-RTOS2 task
#
# Added by isensor/CMakeLists.txt. Needs itransport's sensor_transport
# and isensor's sensor_state_machine.
add_library(bmp390_sensor INTERFACE)

target_include_directories(bmp390_sensor INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
)

target_compile_features(bmp390_sensor INTERFACE cxx_std_17)

target_link_libraries(bmp390_sensor INTERFACE sensor_transport sensor_state_machine)

# xbmp390.h includes cmsis_os2.h.
if(NOT CMSIS_RTOS_INCLUDE_DIR STREQUAL "")
    target_include_directories(bmp390_sensor INTERFACE ${CMSIS_RTOS_INCLUDE_DIR})
endif()

# --- Host test -----------------------------------------------------------
# test/stub/cmsis_os2.h is a small simulation of the RTOS calls xbmp390.h makes.
if(SENSOR_FW_BUILD_TESTS)
    add_executable(bmp390_test test/bmp390_test.cpp)
    target_include_directories(bmp390_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/stub ${CMAKE_CURRENT_SOURCE_DIR}/test)
    target_link_libraries(bmp390_test PRIVATE bmp390_sensor)
    add_test(NAME bmp390_test COMMAND bmp390_test)
endif()

# --- Bosch's own API against the driver, on the same simulated chip --------
# Only with -DBMP3_DIR=<a clone of github.com/boschsensortec/BMP3_SensorAPI>
# (v2.0.6 checked), floating point build.
set(BMP3_DIR "" CACHE PATH "Bosch's BMP3_SensorAPI, for bmp390_ref_test")
if(SENSOR_FW_BUILD_TESTS AND NOT BMP3_DIR STREQUAL "")
    enable_language(C)
    add_executable(bmp390_ref_test test/bmp390_ref_test.cpp ${BMP3_DIR}/bmp3.c)
    target_include_directories(bmp390_ref_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test ${BMP3_DIR})
    target_compile_definitions(bmp390_ref_test PRIVATE BMP3_FLOAT_COMPENSATION)
    target_link_libraries(bmp390_ref_test PRIVATE bmp390_sensor)
    add_test(NAME bmp390_ref_test COMMAND bmp390_ref_test)
endif()
