# vl53l7cx: ST VL53L7CX multizone time-of-flight sensor on I2C: vl53lmz
# (isensor/vl53l8cx/inc/vl53lmz.h, the engine it shares with vl53l8cx) with
# the VL53L7CX's traits, over an I2cBlockTransport.
#   inc/vl53l7cx.h          the traits, ST's init sequence, vl53l7cx<TTransport, N>
#   inc/xvl53l7cx.h         the same driver in its own CMSIS-RTOS2 thread
#   src/vl53l7cx_buffers.c  ST's firmware and tables (third_party/st), compiled
#                           once as C: vl53l7cx_buffers, about 88 KB of flash
#
# Added by isensor/CMakeLists.txt, after vl53l8cx. Needs itransport's
# sensor_transport and isensor's sensor_state_machine.
enable_language(C)

add_library(vl53l7cx_buffers STATIC src/vl53l7cx_buffers.c)
set_target_properties(vl53l7cx_buffers PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${ISENSOR_LIB_DIR})

add_library(vl53l7cx_sensor INTERFACE)
target_include_directories(vl53l7cx_sensor INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/../vl53l8cx/inc
)
target_compile_features(vl53l7cx_sensor INTERFACE cxx_std_17)
target_link_libraries(vl53l7cx_sensor INTERFACE sensor_transport sensor_state_machine vl53l7cx_buffers)
if(NOT CMSIS_RTOS_INCLUDE_DIR STREQUAL "")
    target_include_directories(vl53l7cx_sensor INTERFACE ${CMSIS_RTOS_INCLUDE_DIR})
endif()

# --- Host test -----------------------------------------------------------
# The simulated chip is vl53l8cx's (test/SimVl53l8cx.h, asL7()); it checks
# ST's NVM command against the L8CX's copy (the same bytes), and the
# wrong-chip test runs an L8CX, so vl53l8cx_buffers is linked too.
if(SENSOR_FW_BUILD_TESTS)
    add_executable(vl53l7cx_test test/vl53l7cx_test.cpp)
    target_include_directories(vl53l7cx_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/stub ${CMAKE_CURRENT_SOURCE_DIR}/test
        ${CMAKE_CURRENT_SOURCE_DIR}/../vl53l8cx/test)
    target_link_libraries(vl53l7cx_test PRIVATE vl53l7cx_sensor vl53l8cx_buffers)
    add_test(NAME vl53l7cx_test COMMAND vl53l7cx_test)
endif()

# --- ST's own ULD against the driver, on the same simulated chip ----------
# Only with -DVL53L7CX_REF_DIR=<a clone of github.com/stm32duino/VL53L7CX>
# (library 1.0.3, ULD "VL53L7CX_1.2.3", checked). ST's class compiles
# against vl53l1x/test/ref's Arduino.h and Wire.h stand-ins. Built twice:
# one target per zone and four. ST's vl53l7cx_api.cpp includes its own copy
# of the buffers, but as C++ its const arrays are private to that file, so
# the driver still links vl53l7cx_buffers (the same file's bytes).
set(VL53L7CX_REF_DIR "" CACHE PATH "stm32duino's VL53L7CX (ST's ULD), for vl53l7cx_ref_test")
if(SENSOR_FW_BUILD_TESTS AND NOT VL53L7CX_REF_DIR STREQUAL "")
    foreach(n 1 4)
        if(n EQUAL 1)
            set(name vl53l7cx_ref_test)
        else()
            set(name vl53l7cx_ref${n}_test)
        endif()
        add_executable(${name} test/vl53l7cx_ref_test.cpp
            ${VL53L7CX_REF_DIR}/src/vl53l7cx_api.cpp ${VL53L7CX_REF_DIR}/src/vl53l7cx_platform.cpp)
        target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/inc ${CMAKE_CURRENT_SOURCE_DIR}/test
            ${CMAKE_CURRENT_SOURCE_DIR}/../vl53l8cx/inc ${CMAKE_CURRENT_SOURCE_DIR}/../vl53l8cx/test
            ${CMAKE_CURRENT_SOURCE_DIR}/../vl53l1x/test/ref ${VL53L7CX_REF_DIR}/src)
        target_compile_definitions(${name} PRIVATE REF_N=${n} VL53L7CX_NB_TARGET_PER_ZONE=${n}
            VL53L7CX_DISABLE_MOTION_INDICATOR)
        target_link_libraries(${name} PRIVATE sensor_transport sensor_state_machine vl53l7cx_buffers vl53l8cx_buffers)
        set_source_files_properties(${VL53L7CX_REF_DIR}/src/vl53l7cx_api.cpp ${VL53L7CX_REF_DIR}/src/vl53l7cx_platform.cpp
            TARGET_DIRECTORY ${name} PROPERTIES COMPILE_OPTIONS "-w")
        add_test(NAME ${name} COMMAND ${name})
    endforeach()
endif()
