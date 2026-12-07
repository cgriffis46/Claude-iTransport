# lps35hw: sensor driver, a class template over its transport.
#   inc/lps35hw.h  the class, for any transport, run from your own loop
#   src/lps35hw.tpp  its member definitions, included by inc/lps35hw.h
#   inc/xlps35hw.h  the same driver in its own CMSIS-RTOS2 task
#
# Added by isensor/CMakeLists.txt. Needs itransport's sensor_transport
# and isensor's sensor_state_machine.
add_library(lps35hw_sensor INTERFACE)

target_include_directories(lps35hw_sensor INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
)

target_compile_features(lps35hw_sensor INTERFACE cxx_std_17)

target_link_libraries(lps35hw_sensor INTERFACE sensor_transport sensor_state_machine)

# xlps35hw.h includes cmsis_os2.h.
if(NOT CMSIS_RTOS_INCLUDE_DIR STREQUAL "")
    target_include_directories(lps35hw_sensor INTERFACE ${CMSIS_RTOS_INCLUDE_DIR})
endif()

# --- Host test -----------------------------------------------------------
# test/stub/cmsis_os2.h is a small simulation of the RTOS calls xlps35hw.h makes.
if(SENSOR_FW_BUILD_TESTS)
    add_executable(lps35hw_test test/lps35hw_test.cpp)
    target_include_directories(lps35hw_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/stub)
    target_link_libraries(lps35hw_test PRIVATE lps35hw_sensor)
    add_test(NAME lps35hw_test COMMAND lps35hw_test)
endif()

# The LPS22HB (the B-L475E-IOT01A's) through this driver, against ST's own
# LPS22HB driver on the same simulated chip.
#   LPS22HB_REF_DIR: git clone https://github.com/STMicroelectronics/lps22hb-pid
set(LPS22HB_REF_DIR "" CACHE PATH "A clone of STMicroelectronics/lps22hb-pid, for lps22hb_ref_test")
if(SENSOR_FW_BUILD_TESTS AND NOT LPS22HB_REF_DIR STREQUAL "")
    enable_language(C)
    add_library(lps22hb_st_ref STATIC "${LPS22HB_REF_DIR}/lps22hb_reg.c")
    target_include_directories(lps22hb_st_ref PUBLIC "${LPS22HB_REF_DIR}")
    target_compile_options(lps22hb_st_ref PRIVATE -w)
    add_executable(lps22hb_ref_test test/lps22hb_ref_test.cpp)
    target_link_libraries(lps22hb_ref_test PRIVATE lps35hw_sensor lps22hb_st_ref m)
    add_test(NAME lps22hb_ref_test COMMAND lps22hb_ref_test)
endif()
