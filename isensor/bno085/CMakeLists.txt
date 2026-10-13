# bno085: the BNO085 IMU over its UART (SHTP), a scaffold.
#   inc/xBNO085.h    byte reception and SHTP frame assembly on native
#                    FreeRTOS (a stream buffer, a frame queue, a framer task)
#   src/xBNO085.cpp
# No report parsing yet. Moved here from safeTransport (2026-10-13).
#
# Added by isensor/CMakeLists.txt. Needs itransport's sensor_transport
# (iTransport.h). The library is built only with FREERTOS_INCLUDE_DIRS
# (FreeRTOS.h, task.h, queue.h, stream_buffer.h and FreeRTOSConfig.h's
# folder); the host test builds against test/stub instead.
set(FREERTOS_INCLUDE_DIRS "" CACHE STRING "FreeRTOS include folders, for xBNO085")

if(NOT FREERTOS_INCLUDE_DIRS STREQUAL "")
    add_library(bno085_sensor STATIC
        inc/xBNO085.h
        src/xBNO085.cpp
    )
    target_include_directories(bno085_sensor PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/inc
        ${FREERTOS_INCLUDE_DIRS}
    )
    target_compile_features(bno085_sensor PUBLIC cxx_std_17)
    set_target_properties(bno085_sensor PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${ISENSOR_LIB_DIR})
    target_link_libraries(bno085_sensor PUBLIC sensor_transport)
endif()

# --- Host test -----------------------------------------------------------
# test/stub/ is a single threaded stand-in for the FreeRTOS calls it makes.
if(SENSOR_FW_BUILD_TESTS)
    add_executable(xbno085_test test/xbno085_test.cpp src/xBNO085.cpp)
    target_include_directories(xbno085_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/inc
        ${CMAKE_CURRENT_SOURCE_DIR}/test/stub
    )
    target_link_libraries(xbno085_test PRIVATE sensor_transport)
    add_test(NAME xbno085_test COMMAND xbno085_test)
endif()
