# provision: when a Wi-Fi device runs its setup access point (WifiProvisioner,
# pure logic: no credentials, the BOOT gesture, the setup window, factory
# reset). hw/esp32's EspIdfWifi applies its modes to ESP-IDF's Wi-Fi.
#
# Added by iNetTransport/CMakeLists.txt. Needs nothing else.
add_library(inet_provision STATIC
    inc/WifiProvisioner.h
    src/WifiProvisioner.cpp
)
target_include_directories(inet_provision PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc)
target_compile_features(inet_provision PUBLIC cxx_std_17)
set_target_properties(inet_provision PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${INET_LIB_DIR})

if(SENSOR_FW_BUILD_TESTS)
    add_executable(WifiProvisioner_test test/WifiProvisioner_test.cpp)
    target_link_libraries(WifiProvisioner_test PRIVATE inet_provision)
    add_test(NAME WifiProvisioner_test COMMAND WifiProvisioner_test)
endif()
