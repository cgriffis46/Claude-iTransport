# vl53l1x: ST VL53L1X and VL53L4CD time-of-flight rangefinders, a class
# template over its transport.
#   inc/vl53l1x.h    the class, for any transport, run from your own loop
#   src/vl53l1x.tpp  its member definitions, included by inc/vl53l1x.h
#   inc/xvl53l1x.h   the same driver in its own CMSIS-RTOS2 thread
#
# Added by isensor/CMakeLists.txt. Needs itransport's sensor_transport
# and isensor's sensor_state_machine.
add_library(vl53l1x_sensor INTERFACE)

target_include_directories(vl53l1x_sensor INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
)

target_compile_features(vl53l1x_sensor INTERFACE cxx_std_17)

target_link_libraries(vl53l1x_sensor INTERFACE sensor_transport sensor_state_machine)

# xvl53l1x.h includes cmsis_os2.h.
if(NOT CMSIS_RTOS_INCLUDE_DIR STREQUAL "")
    target_include_directories(vl53l1x_sensor INTERFACE ${CMSIS_RTOS_INCLUDE_DIR})
endif()

# --- Host test -----------------------------------------------------------
# test/stub/cmsis_os2.h is a small simulation of the RTOS calls xvl53l1x.h makes.
if(SENSOR_FW_BUILD_TESTS)
    add_executable(vl53l1x_test test/vl53l1x_test.cpp)
    target_include_directories(vl53l1x_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/stub ${CMAKE_CURRENT_SOURCE_DIR}/test)
    target_link_libraries(vl53l1x_test PRIVATE vl53l1x_sensor)
    add_test(NAME vl53l1x_test COMMAND vl53l1x_test)
endif()

# --- ST's own ULDs against the driver, on the same simulated chip ----------
# Only with both
#   -DVL53L1X_REF_DIR=<a clone of github.com/stm32duino/VL53L1X>
#   -DVL53L4CD_REF_DIR=<a clone of github.com/stm32duino/VL53L4CD>
# test/ref/ stands in for Arduino.h and Wire.h.
set(VL53L1X_REF_DIR "" CACHE PATH "stm32duino's VL53L1X (ST's ULD), for vl53l1x_ref_test")
set(VL53L4CD_REF_DIR "" CACHE PATH "stm32duino's VL53L4CD (ST's ULD), for vl53l1x_ref_test")
if(SENSOR_FW_BUILD_TESTS AND NOT VL53L1X_REF_DIR STREQUAL "" AND NOT VL53L4CD_REF_DIR STREQUAL "")
    add_executable(vl53l1x_ref_test test/vl53l1x_ref_test.cpp
        ${VL53L1X_REF_DIR}/src/vl53l1x_class.cpp
        ${VL53L4CD_REF_DIR}/src/vl53l4cd_api.cpp
        ${VL53L4CD_REF_DIR}/src/platform.cpp
        ${VL53L4CD_REF_DIR}/src/vl53l4cd_calibration.cpp)
    target_include_directories(vl53l1x_ref_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test
        ${CMAKE_CURRENT_SOURCE_DIR}/test/ref ${VL53L1X_REF_DIR}/src ${VL53L4CD_REF_DIR}/src)
    target_link_libraries(vl53l1x_ref_test PRIVATE vl53l1x_sensor)
    # ST's code: its warnings are its own
    set_source_files_properties(${VL53L1X_REF_DIR}/src/vl53l1x_class.cpp ${VL53L4CD_REF_DIR}/src/vl53l4cd_api.cpp
        ${VL53L4CD_REF_DIR}/src/platform.cpp ${VL53L4CD_REF_DIR}/src/vl53l4cd_calibration.cpp PROPERTIES COMPILE_OPTIONS "-w")
    add_test(NAME vl53l1x_ref_test COMMAND vl53l1x_ref_test)
endif()
