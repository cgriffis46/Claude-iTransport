# teseo: an ST Teseo GNSS module on a UART (Teseo-VIC3DA on ST's X-NUCLEO-GNSS2A1,
# Teseo-LIV3F). Its NMEA parser is in ../nmea,
# shared with ublox_gps and mtk3339.
#   inc/Pstm.h  the $PSTM commands it sends (from ST's X-CUBE-GNSS1)
#   inc/teseo.h  the driver, a class template over its iTransport,
#                  run from your own loop (src/teseo.tpp)
#   inc/xteseo.h  the same driver in its own CMSIS-RTOS2 task
#
# Added by isensor/CMakeLists.txt. Needs itransport's sensor_transport,
# isensor's sensor_state_machine and ../nmea's nmea_parser.
add_library(teseo_sensor INTERFACE)

target_include_directories(teseo_sensor INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
)

target_compile_features(teseo_sensor INTERFACE cxx_std_17)

target_link_libraries(teseo_sensor INTERFACE sensor_transport sensor_state_machine nmea_parser)

# xteseo.h includes cmsis_os2.h.
if(NOT CMSIS_RTOS_INCLUDE_DIR STREQUAL "")
    target_include_directories(teseo_sensor INTERFACE ${CMSIS_RTOS_INCLUDE_DIR})
endif()

# --- Host test -----------------------------------------------------------
# teseo_test: the $PSTM builders, and the driver against a simulated
# module; test/stub/cmsis_os2.h is a small simulation of the RTOS calls
# xteseo.h makes.
if(SENSOR_FW_BUILD_TESTS)
    add_executable(teseo_test test/teseo_test.cpp)
    target_include_directories(teseo_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/stub)
    target_link_libraries(teseo_test PRIVATE teseo_sensor)
    add_test(NAME teseo_test COMMAND teseo_test)
endif()
