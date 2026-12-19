# iAQ-Core (ams): sensor driver, a class template over its transport.
#   inc/iaqcore.h  the class, for any transport, run from your own loop
#   src/iaqcore.tpp  its member definitions, included by inc/iaqcore.h
#   inc/xiaqcore.h  the same driver in its own CMSIS-RTOS2 task
#
# Added by isensor/CMakeLists.txt. Needs itransport's sensor_transport
# and isensor's sensor_state_machine.
add_library(iaqcore_sensor INTERFACE)

target_include_directories(iaqcore_sensor INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
)

target_compile_features(iaqcore_sensor INTERFACE cxx_std_17)

target_link_libraries(iaqcore_sensor INTERFACE sensor_transport sensor_state_machine)

# xiaqcore.h includes cmsis_os2.h.
if(NOT CMSIS_RTOS_INCLUDE_DIR STREQUAL "")
    target_include_directories(iaqcore_sensor INTERFACE ${CMSIS_RTOS_INCLUDE_DIR})
endif()

# --- Host test -----------------------------------------------------------
# test/stub/cmsis_os2.h is a small simulation of the RTOS calls xiaqcore.h makes.
if(SENSOR_FW_BUILD_TESTS)
    add_executable(iaqcore_test test/iaqcore_test.cpp)
    target_include_directories(iaqcore_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/stub)
    target_link_libraries(iaqcore_test PRIVATE iaqcore_sensor)
    add_test(NAME iaqcore_test COMMAND iaqcore_test)
endif()
