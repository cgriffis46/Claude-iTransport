# vl53l8cx: ST VL53L8CX multizone time-of-flight sensor on SPI or I2C, a
# class template over its transport (an iBlockTransport) and its targets per
# zone. Also the engine it shares with vl53l7cx (isensor/vl53l7cx):
#   inc/vl53lmz.h           the engine, vl53lmz<TTransport, TChip, N>
#   src/vl53lmz.tpp         its member definitions, included by inc/vl53lmz.h
#   inc/xvl53lmz.h          the engine in its own CMSIS-RTOS2 thread
#   inc/vl53l8cx.h          the VL53L8CX's traits and init sequence: vl53l8cx<TTransport, N>
#   inc/xvl53l8cx.h         xvl53l8cx<TTransport, N>
#   src/vl53l8cx_buffers.c  ST's firmware and tables (third_party/st), compiled
#                           once as C: vl53l8cx_buffers, about 88 KB of flash
#
# Added by isensor/CMakeLists.txt. Needs itransport's sensor_transport
# and isensor's sensor_state_machine.
enable_language(C)

add_library(vl53l8cx_buffers STATIC src/vl53l8cx_buffers.c)
set_target_properties(vl53l8cx_buffers PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${ISENSOR_LIB_DIR})

add_library(vl53l8cx_sensor INTERFACE)

target_include_directories(vl53l8cx_sensor INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
)

target_compile_features(vl53l8cx_sensor INTERFACE cxx_std_17)

target_link_libraries(vl53l8cx_sensor INTERFACE sensor_transport sensor_state_machine vl53l8cx_buffers)

# xvl53lmz.h includes cmsis_os2.h.
if(NOT CMSIS_RTOS_INCLUDE_DIR STREQUAL "")
    target_include_directories(vl53l8cx_sensor INTERFACE ${CMSIS_RTOS_INCLUDE_DIR})
endif()

# --- Host test -----------------------------------------------------------
# test/stub/cmsis_os2.h is a small simulation of the RTOS calls xvl53lmz.h makes.
if(SENSOR_FW_BUILD_TESTS)
    add_executable(vl53l8cx_test test/vl53l8cx_test.cpp)
    target_include_directories(vl53l8cx_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/stub ${CMAKE_CURRENT_SOURCE_DIR}/test)
    target_link_libraries(vl53l8cx_test PRIVATE vl53l8cx_sensor)
    add_test(NAME vl53l8cx_test COMMAND vl53l8cx_test)
endif()

# --- ST's own ULD against the driver, on the same simulated chip ----------
# Only with -DVL53L8CX_REF_DIR=<a clone of github.com/stm32duino/VL53L8CX>
# (library 2.1.0, ULD 1.3.0, checked). Built twice: one target per zone
# and four. ST's vl53l8cx_api.c brings its own copy of the buffers, so
# vl53l8cx_buffers isn't linked.
set(VL53L8CX_REF_DIR "" CACHE PATH "stm32duino's VL53L8CX (ST's ULD), for vl53l8cx_ref_test")
if(SENSOR_FW_BUILD_TESTS AND NOT VL53L8CX_REF_DIR STREQUAL "")
    foreach(n 1 4)
        if(n EQUAL 1)
            set(name vl53l8cx_ref_test)
        else()
            set(name vl53l8cx_ref${n}_test)
        endif()
        add_executable(${name} test/vl53l8cx_ref_test.cpp
            ${VL53L8CX_REF_DIR}/src/vl53l8cx_api.c ${VL53L8CX_REF_DIR}/src/vl53l8cx_platform.c)
        target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/inc ${CMAKE_CURRENT_SOURCE_DIR}/test
            ${VL53L8CX_REF_DIR}/src)
        target_compile_definitions(${name} PRIVATE REF_N=${n} VL53L8CX_NB_TARGET_PER_ZONE=${n}
            VL53L8CX_DISABLE_MOTION_INDICATOR)
        target_link_libraries(${name} PRIVATE sensor_transport sensor_state_machine)
        set_source_files_properties(${VL53L8CX_REF_DIR}/src/vl53l8cx_api.c ${VL53L8CX_REF_DIR}/src/vl53l8cx_platform.c
            TARGET_DIRECTORY ${name} PROPERTIES COMPILE_OPTIONS "-w")
        add_test(NAME ${name} COMMAND ${name})
    endforeach()
endif()
