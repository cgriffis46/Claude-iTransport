# analog: probes read through itransport's iAnalogInput (an ADC channel's
# latest average), header only:
#   inc/PhProbe.h  a pH electrode behind an amplifier board
#   inc/EcProbe.h  an EC (conductivity) probe behind its board, and TDS
#   inc/Mics5524.h a MiCS-5524 MOS gas sensor (Rs, Rs/R0, heater, warm-up)
#
# Added by isensor/CMakeLists.txt. Needs itransport's sensor_transport
# (for iAnalogInput.h).
add_library(analog_probes INTERFACE)
target_include_directories(analog_probes INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/inc)
target_compile_features(analog_probes INTERFACE cxx_std_17)
target_link_libraries(analog_probes INTERFACE sensor_transport)

if(SENSOR_FW_BUILD_TESTS)
    add_executable(analog_probe_test test/analog_probe_test.cpp)
    target_link_libraries(analog_probe_test PRIVATE analog_probes)
    add_test(NAME analog_probe_test COMMAND analog_probe_test)
    add_executable(mics5524_test test/mics5524_test.cpp)
    target_link_libraries(mics5524_test PRIVATE analog_probes)
    add_test(NAME mics5524_test COMMAND mics5524_test)
endif()
