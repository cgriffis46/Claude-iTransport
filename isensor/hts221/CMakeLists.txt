# hts221: ST HTS221 humidity and temperature sensor driver, a class
# template over its transport.
#   inc/hts221.h    the class, for any transport, run from your own loop
#   src/hts221.tpp  its member definitions, included by inc/hts221.h
#   inc/xhts221.h   the same driver sleeping with CMSIS-RTOS2's osDelay()
#
# Added by isensor/CMakeLists.txt. Needs itransport's sensor_transport
# and isensor's sensor_state_machine.
add_library(hts221_sensor INTERFACE)

target_include_directories(hts221_sensor INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
)

target_compile_features(hts221_sensor INTERFACE cxx_std_17)

target_link_libraries(hts221_sensor INTERFACE sensor_transport sensor_state_machine)

# xhts221.h includes cmsis_os2.h.
if(NOT CMSIS_RTOS_INCLUDE_DIR STREQUAL "")
    target_include_directories(hts221_sensor INTERFACE ${CMSIS_RTOS_INCLUDE_DIR})
endif()

# ST's own driver, to check this one against (stm32-hts221: hts221.c and hts221_reg.c).
set(HTS221_REF_DIR "" CACHE PATH "A clone of STMicroelectronics/stm32-hts221, for hts221_ref_test")

# --- Host tests ----------------------------------------------------------
# test/stub/cmsis_os2.h is a small simulation of the RTOS calls xhts221.h makes.
if(SENSOR_FW_BUILD_TESTS)
    add_executable(hts221_test test/hts221_test.cpp)
    target_include_directories(hts221_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub ${CMAKE_CURRENT_SOURCE_DIR}/test)
    target_link_libraries(hts221_test PRIVATE hts221_sensor)
    add_test(NAME hts221_test COMMAND hts221_test)

    if(NOT HTS221_REF_DIR STREQUAL "")
        enable_language(C)
        add_library(hts221_st_ref STATIC "${HTS221_REF_DIR}/hts221.c" "${HTS221_REF_DIR}/hts221_reg.c")
        set_target_properties(hts221_st_ref PROPERTIES C_STANDARD 11)
        target_include_directories(hts221_st_ref PRIVATE "${HTS221_REF_DIR}")
        target_compile_options(hts221_st_ref PRIVATE -w)
        add_executable(hts221_ref_test test/hts221_ref_test.cpp)
        target_include_directories(hts221_ref_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test)
        target_compile_definitions(hts221_ref_test PRIVATE HTS221_REF_HEADER="${HTS221_REF_DIR}/hts221.h")
        target_link_libraries(hts221_ref_test PRIVATE hts221_sensor hts221_st_ref m)
        add_test(NAME hts221_ref_test COMMAND hts221_ref_test)
    endif()
endif()
