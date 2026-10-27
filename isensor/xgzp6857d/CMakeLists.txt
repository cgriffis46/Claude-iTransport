# xgzp6857d: CFSensor XGZP6857D (XGZP68xxD) gauge pressure sensor driver,
# a class template over its transport.
#   inc/xgzp6857d.h    the class, for any transport, run from your own loop
#   src/xgzp6857d.tpp  its member definitions, included by inc/xgzp6857d.h
#   inc/xxgzp6857d.h   the same driver sleeping with CMSIS-RTOS2's osDelay()
#
# Added by isensor/CMakeLists.txt. Needs itransport's sensor_transport
# and isensor's sensor_state_machine.
add_library(xgzp6857d_sensor INTERFACE)

target_include_directories(xgzp6857d_sensor INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
)

target_compile_features(xgzp6857d_sensor INTERFACE cxx_std_17)

target_link_libraries(xgzp6857d_sensor INTERFACE sensor_transport sensor_state_machine)

# xxgzp6857d.h includes cmsis_os2.h.
if(NOT CMSIS_RTOS_INCLUDE_DIR STREQUAL "")
    target_include_directories(xgzp6857d_sensor INTERFACE ${CMSIS_RTOS_INCLUDE_DIR})
endif()

# --- Host test -----------------------------------------------------------
# test/stub/cmsis_os2.h is a small simulation of the RTOS calls xxgzp6857d.h makes.
if(SENSOR_FW_BUILD_TESTS)
    add_executable(xgzp6857d_test test/xgzp6857d_test.cpp)
    target_include_directories(xgzp6857d_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/stub)
    target_link_libraries(xgzp6857d_test PRIVATE xgzp6857d_sensor)
    add_test(NAME xgzp6857d_test COMMAND xgzp6857d_test)
endif()
