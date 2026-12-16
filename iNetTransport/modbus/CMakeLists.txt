# modbus: a Modbus TCP server, reads only (the owner's choice, 2026-12-15).
# ModbusTcp (the frame codec, pure logic) and ModbusTagMap (registers and
# bits over an iDisplay iTagSource: the HMI's tags) in inet_modbus;
# hw/freertos/xModbusTcpServer (one connection on an xNetInterface) is
# compiled by the application, as the other hw/freertos classes are.
#
# Added by iNetTransport/CMakeLists.txt. Needs iDisplay's hmi/inc
# (iTagSource.h), found through IDISPLAY_DIR.
set(IDISPLAY_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../iDisplay CACHE PATH "The iDisplay folder")

add_library(inet_modbus STATIC
    inc/ModbusTcp.h
    src/ModbusTcp.cpp
    inc/ModbusTagMap.h
    src/ModbusTagMap.cpp
)
target_include_directories(inet_modbus PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc ${IDISPLAY_DIR}/hmi/inc)
target_compile_features(inet_modbus PUBLIC cxx_std_17)
set_target_properties(inet_modbus PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${INET_LIB_DIR})

# --- Host test -----------------------------------------------------------
# The codec and the map on a stand-in tag source. The server's test, over
# real sockets on linux_rtos with pymodbus, is in iNetTransport/CMakeLists.txt.
if(SENSOR_FW_BUILD_TESTS)
    add_executable(modbus_tcp_test test/modbus_tcp_test.cpp)
    target_link_libraries(modbus_tcp_test PRIVATE inet_modbus)
    add_test(NAME modbus_tcp_test COMMAND modbus_tcp_test)
endif()
