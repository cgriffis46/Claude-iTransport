# ds1307: sensor driver, a class template over its transport.
#   inc/ds1307.h  the class, for any transport, run from your own loop
#   src/ds1307.tpp  its member definitions, included by inc/ds1307.h
#   inc/xds1307.h  the same driver in its own CMSIS-RTOS2 task
#
# Added by isensor/CMakeLists.txt. Needs itransport's sensor_transport
# and isensor's sensor_state_machine.
add_library(ds1307_sensor INTERFACE)

target_include_directories(ds1307_sensor INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
)

target_compile_features(ds1307_sensor INTERFACE cxx_std_17)

target_link_libraries(ds1307_sensor INTERFACE sensor_transport sensor_state_machine)

# xds1307.h includes cmsis_os2.h.
if(NOT CMSIS_RTOS_INCLUDE_DIR STREQUAL "")
    target_include_directories(ds1307_sensor INTERFACE ${CMSIS_RTOS_INCLUDE_DIR})
endif()

# --- Host test -----------------------------------------------------------
# test/stub/cmsis_os2.h is a small simulation of the RTOS calls xds1307.h makes.
if(SENSOR_FW_BUILD_TESTS)
    add_executable(ds1307_test test/ds1307_test.cpp)
    target_include_directories(ds1307_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/stub)
    target_link_libraries(ds1307_test PRIVATE ds1307_sensor)
    add_test(NAME ds1307_test COMMAND ds1307_test)
endif()
