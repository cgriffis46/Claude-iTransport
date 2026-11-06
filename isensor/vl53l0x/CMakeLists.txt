# vl53l0x: ST VL53L0X time-of-flight rangefinder, a class
# template over its transport.
#   inc/vl53l0x.h    the class, for any transport, run from your own loop
#   src/vl53l0x.tpp  its member definitions, included by inc/vl53l0x.h
#   inc/xvl53l0x.h   the same driver in its own CMSIS-RTOS2 thread
#
# Added by isensor/CMakeLists.txt. Needs itransport's sensor_transport
# and isensor's sensor_state_machine.
add_library(vl53l0x_sensor INTERFACE)

target_include_directories(vl53l0x_sensor INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
)

target_compile_features(vl53l0x_sensor INTERFACE cxx_std_17)

target_link_libraries(vl53l0x_sensor INTERFACE sensor_transport sensor_state_machine)

# xvl53l0x.h includes cmsis_os2.h.
if(NOT CMSIS_RTOS_INCLUDE_DIR STREQUAL "")
    target_include_directories(vl53l0x_sensor INTERFACE ${CMSIS_RTOS_INCLUDE_DIR})
endif()

# --- Host test -----------------------------------------------------------
# test/stub/cmsis_os2.h is a small simulation of the RTOS calls xvl53l0x.h makes.
if(SENSOR_FW_BUILD_TESTS)
    add_executable(vl53l0x_test test/vl53l0x_test.cpp)
    target_include_directories(vl53l0x_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/stub ${CMAKE_CURRENT_SOURCE_DIR}/test)
    target_link_libraries(vl53l0x_test PRIVATE vl53l0x_sensor)
    add_test(NAME vl53l0x_test COMMAND vl53l0x_test)
endif()

# --- Pololu's library against the driver, on the same simulated chip ------
# Only with -DVL53L0X_REF_DIR=<a clone of github.com/pololu/vl53l0x-arduino>
# (v1.3.1 checked). isensor/vl53l1x/test/ref/ stands in for Arduino.h and Wire.h.
set(VL53L0X_REF_DIR "" CACHE PATH "Pololu's vl53l0x-arduino, for vl53l0x_ref_test")
if(SENSOR_FW_BUILD_TESTS AND NOT VL53L0X_REF_DIR STREQUAL "")
    add_executable(vl53l0x_ref_test test/vl53l0x_ref_test.cpp ${VL53L0X_REF_DIR}/VL53L0X.cpp)
    target_include_directories(vl53l0x_ref_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test
        ${CMAKE_CURRENT_SOURCE_DIR}/../vl53l1x/test/ref ${VL53L0X_REF_DIR})
    target_link_libraries(vl53l0x_ref_test PRIVATE vl53l0x_sensor)
    set_source_files_properties(${VL53L0X_REF_DIR}/VL53L0X.cpp PROPERTIES COMPILE_OPTIONS "-w")
    add_test(NAME vl53l0x_ref_test COMMAND vl53l0x_ref_test)
endif()
