# ds3231: sensor driver, a class template over its transport.
#   inc/ds3231.h  the class, for any transport, run from your own loop
#   src/ds3231.tpp  its member definitions, included by inc/ds3231.h
#   inc/xds3231.h  the same driver in its own CMSIS-RTOS2 task
#
# Added by isensor/CMakeLists.txt. Needs itransport's sensor_transport
# and isensor's sensor_state_machine.
add_library(ds3231_sensor INTERFACE)

target_include_directories(ds3231_sensor INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
)

target_compile_features(ds3231_sensor INTERFACE cxx_std_17)

target_link_libraries(ds3231_sensor INTERFACE sensor_transport sensor_state_machine)

# xds3231.h includes cmsis_os2.h.
if(NOT CMSIS_RTOS_INCLUDE_DIR STREQUAL "")
    target_include_directories(ds3231_sensor INTERFACE ${CMSIS_RTOS_INCLUDE_DIR})
endif()

# --- Host test -----------------------------------------------------------
# test/stub/cmsis_os2.h is a small simulation of the RTOS calls xds3231.h makes.
if(SENSOR_FW_BUILD_TESTS)
    add_executable(ds3231_test test/ds3231_test.cpp)
    target_include_directories(ds3231_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/stub)
    target_link_libraries(ds3231_test PRIVATE ds3231_sensor)
    add_test(NAME ds3231_test COMMAND ds3231_test)
endif()
