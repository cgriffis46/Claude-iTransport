# ism43362: the Inventek ISM43362 (eS-WiFi) in SPI mode, the
# B-L475E-IOT01A's Wi-Fi, as an iWifiDevice.
#   inc/iEsWifiBus.h   the bus it needs (READY, reset, chip-select windows)
#   inc/Ism43362.h     the driver, a plain class over an iEsWifiBus
#   src/Ism43362.cpp   its state machine
#
# Added by iNetTransport/CMakeLists.txt. Needs inet_core (iNetDevice).
#
# ISM43362_REF_DIR: STM32CubeL4's B-L475E-IOT01A WiFi common folder
# (Projects/B-L475E-IOT01A/Applications/WiFi/Common, with Inc/es_wifi.h and
# Src/es_wifi.c; https://github.com/STMicroelectronics/STM32CubeL4). With
# host tests on, Ism43362Ref_test runs ST's es_wifi.c against the simulated
# module the driver's test uses.
add_library(ism43362_driver STATIC src/Ism43362.cpp)

target_include_directories(ism43362_driver PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
)

target_compile_features(ism43362_driver PUBLIC cxx_std_17)

target_link_libraries(ism43362_driver PUBLIC inet_core)

set(ISM43362_REF_DIR "" CACHE PATH "STM32CubeL4's B-L475E-IOT01A WiFi Common folder (ST's es_wifi.c), for Ism43362Ref_test")

# --- Host tests ----------------------------------------------------------
if(SENSOR_FW_BUILD_TESTS)
    add_executable(Ism43362_test test/Ism43362_test.cpp)
    target_include_directories(Ism43362_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../test/sim)
    target_link_libraries(Ism43362_test PRIVATE ism43362_driver)
    add_test(NAME Ism43362_test COMMAND Ism43362_test)

    if(NOT ISM43362_REF_DIR STREQUAL "")
        enable_language(C)
        if(NOT EXISTS ${ISM43362_REF_DIR}/Src/es_wifi.c OR NOT EXISTS ${ISM43362_REF_DIR}/Inc/es_wifi_conf_template.h)
            message(FATAL_ERROR "ISM43362_REF_DIR: no Src/es_wifi.c and Inc/es_wifi_conf_template.h under ${ISM43362_REF_DIR}")
        endif()
        # ST's configuration template, switched to SPI (the board's).
        file(READ ${ISM43362_REF_DIR}/Inc/es_wifi_conf_template.h _conf)
        string(REGEX REPLACE "#define ES_WIFI_USE_SPI +0" "#define ES_WIFI_USE_SPI 1" _conf "${_conf}")
        if(NOT _conf MATCHES "#define ES_WIFI_USE_SPI 1")
            message(FATAL_ERROR "ISM43362_REF_DIR: ES_WIFI_USE_SPI not found in the template")
        endif()
        file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/es_wifi_ref/es_wifi_conf.h "${_conf}")
        add_library(es_wifi_ref STATIC ${ISM43362_REF_DIR}/Src/es_wifi.c)
        target_include_directories(es_wifi_ref PUBLIC ${CMAKE_CURRENT_BINARY_DIR}/es_wifi_ref ${ISM43362_REF_DIR}/Inc)
        target_compile_options(es_wifi_ref PRIVATE -w)   # their code, as it comes

        add_executable(Ism43362Ref_test test/Ism43362Ref_test.cpp)
        target_include_directories(Ism43362Ref_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../test/sim)
        target_link_libraries(Ism43362Ref_test PRIVATE es_wifi_ref ism43362_driver)
        add_test(NAME Ism43362Ref_test COMMAND Ism43362Ref_test)
    endif()
endif()
