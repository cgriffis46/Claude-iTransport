# bme680: sensor driver, a class template over its transport.
#   inc/bme680.h  the class, for any transport, run from your own loop
#   src/bme680.tpp  its member definitions, included by inc/bme680.h
#   inc/xbme680.h  the same driver in its own CMSIS-RTOS2 task
#
# Added by isensor/CMakeLists.txt. Needs itransport's sensor_transport
# and isensor's sensor_state_machine.
add_library(bme680_sensor INTERFACE)

target_include_directories(bme680_sensor INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
)

target_compile_features(bme680_sensor INTERFACE cxx_std_17)

target_link_libraries(bme680_sensor INTERFACE sensor_transport sensor_state_machine)

# xbme680.h includes cmsis_os2.h.
if(NOT CMSIS_RTOS_INCLUDE_DIR STREQUAL "")
    target_include_directories(bme680_sensor INTERFACE ${CMSIS_RTOS_INCLUDE_DIR})
endif()

# --- Host test -----------------------------------------------------------
# test/stub/cmsis_os2.h is a small simulation of the RTOS calls xbme680.h makes.
if(SENSOR_FW_BUILD_TESTS)
    add_executable(bme680_test test/bme680_test.cpp)
    target_include_directories(bme680_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/stub ${CMAKE_CURRENT_SOURCE_DIR}/test)
    target_link_libraries(bme680_test PRIVATE bme680_sensor)
    add_test(NAME bme680_test COMMAND bme680_test)
endif()

# --- Bosch's own API against the driver, on the same simulated chip --------
# Only with -DBME68X_DIR=<a clone of github.com/boschsensortec/BME68x_SensorAPI>
# (v4.4.8 checked). Two builds of it: integer (readings must match to the
# bit) and floating point (within a tolerance).
set(BME68X_DIR "" CACHE PATH "Bosch's BME68x_SensorAPI, for bme680_ref_test")
if(SENSOR_FW_BUILD_TESTS AND NOT BME68X_DIR STREQUAL "")
    enable_language(C)
    foreach(variant int float)
        add_executable(bme680_ref_${variant}_test test/bme680_ref_test.cpp ${BME68X_DIR}/bme68x.c)
        target_include_directories(bme680_ref_${variant}_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test ${BME68X_DIR})
        target_link_libraries(bme680_ref_${variant}_test PRIVATE bme680_sensor)
        if(variant STREQUAL "int")
            target_compile_definitions(bme680_ref_${variant}_test PRIVATE BME68X_DO_NOT_USE_FPU)
        endif()
        add_test(NAME bme680_ref_${variant}_test COMMAND bme680_ref_${variant}_test)
    endforeach()
endif()
