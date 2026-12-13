# iDisplay: displays and the GUI that runs on them.
#
#   inc/, src/          display_core: iTextSurface (a grid of character
#                       cells), MonoCanvas (a 1 bit frame buffer that is
#                       also one), the 5x7 font, and iDisplayDevice, the
#                       interface every display driver provides
#   ssd1306/            SSD1306 OLED driver, a class template over its
#                       transport (I2C or 4-wire SPI), with a host test
#   gui/                idisplay_gui: screens, the screen stack, menus,
#                       fields and button debouncing. No RTOS
#   hw/freertos/        xGui, the GUI task, xGuiButton and xGuiTicker
#                       (CMSIS-RTOS2), with a host test
#   hmi/                idisplay_hmi: xHmi, an HMI drawn from tables that
#                       hmi/tools/hmi_gen.py makes from JSON, with values
#                       from an iTagSource; idisplay_add_hmi() runs the
#                       generator at build time. Also xTagTable (variables
#                       as tags) and xLabel/xCell (readings in a block)
#   terminal/           idisplay_terminal: a VT100 terminal as a display,
#                       its keys, the log's last lines, and xShell
#
# Needs itransport's sensor_transport and isensor's SensorStateMachine
# (for the drivers). Built on its own, this file adds itransport from
# ITRANSPORT_DIR and finds SensorStateMachine.h in ISENSOR_DIR/inc.
# xShell's logins need iAuth (IAUTH_DIR, which needs iRadio's SHA-256).
#
# Building and running the host tests on a PC:
#   cmake -B build -DSENSOR_FW_HARDWARE=HOST -DITRANSPORT_BUILD_WIRINGPI=OFF \
#         -DSENSOR_FW_BUILD_TESTS=ON
#   cmake --build build
#   ctest --test-dir build
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.16)
    project(idisplay LANGUAGES CXX)

    option(SENSOR_FW_BUILD_TESTS "Build the host tests (no hardware, HAL or RTOS needed)" OFF)
    if(SENSOR_FW_BUILD_TESTS)
        enable_testing()
    endif()
endif()

set(ITRANSPORT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../iTransport/itransport
    CACHE PATH "The itransport folder to build against")
set(ISENSOR_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../isensor
    CACHE PATH "The isensor folder (for SensorStateMachine.h)")

if(NOT TARGET sensor_transport)
    add_subdirectory(${ITRANSPORT_DIR} itransport)
endif()

# iAuth (users and passwords) for xShell's logins.
set(IAUTH_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../iAuth CACHE PATH "The iAuth folder")
if(NOT TARGET iauth)
    add_subdirectory(${IAUTH_DIR} iauth)
endif()

# isensor defines this target when it is in the same build.
if(NOT TARGET sensor_state_machine)
    add_library(sensor_state_machine INTERFACE)
    target_include_directories(sensor_state_machine INTERFACE ${ISENSOR_DIR}/inc)
    target_compile_features(sensor_state_machine INTERFACE cxx_std_17)
endif()

set(CMSIS_RTOS_INCLUDE_DIR "" CACHE PATH "Directory containing cmsis_os2.h")

# Static libraries are written to iDisplay/lib rather than the build tree.
set(IDISPLAY_LIB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/lib)

# --- display_core ----------------------------------------------------------
add_library(display_core STATIC
    inc/iTextSurface.h
    inc/MonoCanvas.h
    inc/Font5x7.h
    inc/iDisplayDevice.h
    inc/xDisplayMirror.h
    src/iTextSurface.cpp
    src/MonoCanvas.cpp
    src/Font5x7.cpp
    src/xDisplayMirror.cpp
)
target_include_directories(display_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc)
target_compile_features(display_core PUBLIC cxx_std_17)
set_target_properties(display_core PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${IDISPLAY_LIB_DIR})

# --- idisplay_gui ----------------------------------------------------------
add_library(idisplay_gui STATIC
    gui/inc/xGuiEvent.h
    gui/inc/xScreen.h
    gui/inc/xGuiCore.h
    gui/inc/xMenu.h
    gui/inc/xFields.h
    gui/inc/xButton.h
    gui/inc/xTime.h
    gui/src/xGuiCore.cpp
    gui/src/xMenu.cpp
    gui/src/xFields.cpp
    gui/src/xButton.cpp
    gui/src/xTime.cpp
)
target_include_directories(idisplay_gui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/gui/inc)
target_link_libraries(idisplay_gui PUBLIC display_core)
set_target_properties(idisplay_gui PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${IDISPLAY_LIB_DIR})

# --- idisplay_hmi -----------------------------------------------------------
add_library(idisplay_hmi STATIC
    hmi/inc/iTagSource.h
    hmi/inc/xHmiLayout.h
    hmi/inc/xHmi.h
    hmi/inc/xFormat.h
    hmi/inc/xTagTable.h
    hmi/inc/xCell.h
    hmi/inc/xTagJson.h
    hmi/src/xHmi.cpp
    hmi/src/xTagTable.cpp
    hmi/src/xCell.cpp
    hmi/src/xTagJson.cpp
)
target_include_directories(idisplay_hmi PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/hmi/inc)
target_link_libraries(idisplay_hmi PUBLIC idisplay_gui)
set_target_properties(idisplay_hmi PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${IDISPLAY_LIB_DIR})

# --- idisplay_terminal -------------------------------------------------------
# A serial terminal as a display (xTerminal, xTerminalKeys), the log's last
# lines (xLogLines, xLogScreen) and a command line for the HMI (xShell),
# over itransport's iTransport.
add_library(idisplay_terminal STATIC
    terminal/inc/xTerminal.h
    terminal/inc/xTerminalKeys.h
    terminal/inc/xLogLines.h
    terminal/inc/xLogScreen.h
    terminal/inc/xShell.h
    terminal/src/xTerminal.cpp
    terminal/src/xTerminalKeys.cpp
    terminal/src/xLogLines.cpp
    terminal/src/xLogScreen.cpp
    terminal/src/xShell.cpp
    terminal/src/xShellAuth.cpp
    terminal/src/xShellWifi.cpp
    terminal/src/xShellProg.cpp
)
target_include_directories(idisplay_terminal PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/terminal/inc)
target_link_libraries(idisplay_terminal PUBLIC idisplay_hmi sensor_transport iauth)
set_target_properties(idisplay_terminal PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${IDISPLAY_LIB_DIR})

# idisplay_add_hmi(<target> <json> [NAME <name>] [SAMPLES])
# Runs hmi_gen.py on the JSON at build time and compiles <name>_hmi.cpp
# into the target, with its folder on the include path; the preview page
# is written next to it (${CMAKE_CURRENT_BINARY_DIR}/hmi_<name>/). NAME is
# the JSON's "name" (default: the file's name without .json).
set(IDISPLAY_HMI_TOOLS ${CMAKE_CURRENT_SOURCE_DIR}/hmi/tools CACHE INTERNAL "")
set(IDISPLAY_FONT_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/src/Font5x7.cpp CACHE INTERNAL "")
function(idisplay_add_hmi target json)
    cmake_parse_arguments(HMI "SAMPLES" "NAME" "" ${ARGN})
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    get_filename_component(json ${json} ABSOLUTE)
    if(NOT HMI_NAME)
        get_filename_component(HMI_NAME ${json} NAME_WE)
    endif()
    set(out ${CMAKE_CURRENT_BINARY_DIR}/hmi_${HMI_NAME})
    set(outputs ${out}/${HMI_NAME}_hmi.h ${out}/${HMI_NAME}_hmi.cpp ${out}/${HMI_NAME}_preview.html)
    set(flags)
    if(HMI_SAMPLES)
        list(APPEND outputs ${out}/${HMI_NAME}_hmi_samples.h)
        list(APPEND flags --samples)
    endif()
    add_custom_command(OUTPUT ${outputs}
        COMMAND Python3::Interpreter ${IDISPLAY_HMI_TOOLS}/hmi_gen.py ${json} --out-dir ${out} --force ${flags}
        DEPENDS ${json} ${IDISPLAY_HMI_TOOLS}/hmi_gen.py ${IDISPLAY_HMI_TOOLS}/hmi_render.js
                ${IDISPLAY_HMI_TOOLS}/preview_template.html ${IDISPLAY_FONT_SOURCE}
        COMMENT "hmi_gen.py ${HMI_NAME}"
        VERBATIM)
    target_sources(${target} PRIVATE ${out}/${HMI_NAME}_hmi.cpp ${outputs})
    target_include_directories(${target} PRIVATE ${out})
    target_link_libraries(${target} PRIVATE idisplay_hmi)
endfunction()

# --- xgui ------------------------------------------------------------------
# The GUI task. Built whenever CMSIS_RTOS_INCLUDE_DIR is set.
if(NOT CMSIS_RTOS_INCLUDE_DIR STREQUAL "")
    add_library(xgui STATIC
        hw/freertos/inc/xGui.h
        hw/freertos/src/xGui.cpp
    )
    target_include_directories(xgui PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
        ${CMSIS_RTOS_INCLUDE_DIR}
    )
    target_link_libraries(xgui PUBLIC idisplay_gui)
    set_target_properties(xgui PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${IDISPLAY_LIB_DIR})
endif()

# --- Display drivers ---------------------------------------------------------
foreach(display_dir ssd1306 hd44780)
    add_subdirectory(${display_dir})
endforeach()

# --- Host tests --------------------------------------------------------------
# gui_test runs the GUI core, the widgets, the buttons and xGui over a
# simulated queue (hw/freertos/test/stub/cmsis_os2.h) and a fake display.
if(SENSOR_FW_BUILD_TESTS)
    add_executable(gui_test hw/freertos/test/gui_test.cpp hw/freertos/src/xGui.cpp)
    target_include_directories(gui_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/test/stub
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
    )
    target_link_libraries(gui_test PRIVATE idisplay_gui)
    add_test(NAME gui_test COMMAND gui_test)

    # cell_test: xLabel, xCell and xTagTable. terminal_test: xTerminal on a
    # VT100 model, its keys, the mirror and the log, also under xGui.
    add_executable(cell_test hmi/test/cell_test.cpp)
    target_link_libraries(cell_test PRIVATE idisplay_hmi)
    add_test(NAME cell_test COMMAND cell_test)
    add_executable(terminal_test terminal/test/terminal_test.cpp hw/freertos/src/xGui.cpp)
    target_include_directories(terminal_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/test/stub
        ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
    )
    target_link_libraries(terminal_test PRIVATE idisplay_terminal)
    add_test(NAME terminal_test COMMAND terminal_test)

    # tag_json_test: the /api/tags answer the preview page's Live mode
    # reads; tag_json_page_test (with node) parses it with the page's code.
    add_executable(tag_json_test hmi/test/tag_json_test.cpp)
    target_link_libraries(tag_json_test PRIVATE idisplay_hmi)
    add_test(NAME tag_json_test COMMAND tag_json_test)
    find_program(NODE_EXECUTABLE node)
    if(NODE_EXECUTABLE)
        add_test(NAME tag_json_page_test COMMAND ${NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/hmi/test/tag_json_page_test.cjs
                 $<TARGET_FILE:tag_json_test>)
    endif()

    # hmi_test draws the example HMI (hmi/examples/plant.json) through xHmi
    # and xGui; hmi_render_test (with node) draws the same with the
    # generated preview page's code and compares; hmi_gen_test checks
    # what the generator accepts and refuses.
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_FOUND)
        add_executable(hmi_test hmi/test/hmi_test.cpp hw/freertos/src/xGui.cpp)
        target_include_directories(hmi_test PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/test/stub
            ${CMAKE_CURRENT_SOURCE_DIR}/hw/freertos/inc
        )
        idisplay_add_hmi(hmi_test hmi/examples/plant.json NAME plant SAMPLES)
        add_test(NAME hmi_test COMMAND hmi_test)
        # shell_test: xShell over the same example HMI.
        add_executable(shell_test terminal/test/shell_test.cpp)
        idisplay_add_hmi(shell_test hmi/examples/plant.json NAME plant SAMPLES)
        target_link_libraries(shell_test PRIVATE idisplay_terminal)
        add_test(NAME shell_test COMMAND shell_test)
        # shell_auth_test: xShell's logins (iAuth).
        add_executable(shell_auth_test terminal/test/shell_auth_test.cpp)
        idisplay_add_hmi(shell_auth_test hmi/examples/plant.json NAME plant SAMPLES)
        target_link_libraries(shell_auth_test PRIVATE idisplay_terminal)
        add_test(NAME shell_auth_test COMMAND shell_auth_test)
        # prog_upload_test: tools/prog_upload.py to xShell on a pseudo-terminal
        # (skipped without pyserial).
        add_executable(shell_pty_host terminal/test/shell_pty_host.cpp)
        idisplay_add_hmi(shell_pty_host hmi/examples/plant.json NAME plant SAMPLES)
        target_link_libraries(shell_pty_host PRIVATE idisplay_terminal)
        set(MPY_CROSS "" CACHE FILEPATH "mpy-cross 1.24.1, for prog_upload_test's .py case")
        add_test(NAME prog_upload_test COMMAND Python3::Interpreter
                 ${CMAKE_CURRENT_SOURCE_DIR}/terminal/test/test_prog_upload.py $<TARGET_FILE:shell_pty_host> ${MPY_CROSS})
        set_tests_properties(prog_upload_test PROPERTIES TIMEOUT 300)
        add_test(NAME hmi_gen_test COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/hmi/test/test_hmi_gen.py)
        find_program(NODE_EXECUTABLE node)
        if(NODE_EXECUTABLE)
            add_test(NAME hmi_render_test COMMAND ${NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/hmi/test/hmi_render_test.cjs
                     $<TARGET_FILE:hmi_test> ${CMAKE_CURRENT_BINARY_DIR}/hmi_plant/plant_preview.html)
        endif()
    endif()
endif()
