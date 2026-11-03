# wind: the wind vane and averaged wind. See iWeather/CMakeLists.txt and
# wind/README.md. Added by iWeather/CMakeLists.txt.

# --- weather_wind (header only) --------------------------------------------------
# Needs itransport's headers (iTransport.h, iAnalogInput.h, ModbusRtu.h);
# Rs485WindVane runs on ModbusRtuMaster, which is in itransport's
# sensor_transport library.
add_library(weather_wind INTERFACE)
target_include_directories(weather_wind INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${ITRANSPORT_DIR}/inc
)
target_compile_features(weather_wind INTERFACE cxx_std_17)

# --- host test ---------------------------------------------------------------------
# ModbusRtuMaster is compiled in from ITRANSPORT_DIR, so this module
# doesn't pull in itransport's whole build.
if(SENSOR_FW_BUILD_TESTS)
    add_executable(wind_test
        test/wind_test.cpp
        ${ITRANSPORT_DIR}/src/ModbusRtuMaster.cpp
    )
    target_link_libraries(wind_test PRIVATE weather_wind)
    add_test(NAME wind_test COMMAND wind_test)
    set_tests_properties(wind_test PROPERTIES TIMEOUT 60)
endif()
