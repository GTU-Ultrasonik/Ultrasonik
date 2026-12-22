# M3: the control core (C11), the HIL tools with the virtual board, the live panel and all tests.
#   cmake --workflow --preset default      configures, builds and tests; run it in this folder
# The ESP32 firmware itself is still built with PlatformIO (platformio.ini: esp32, esp32_simball);
# this file builds everything that runs on a computer, from the same core sources.
cmake_minimum_required(VERSION 3.25)
project(ultrasonik_m3 C)
enable_testing()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON) # gnu11, as the native and ESP32 builds
# our warnings, on our targets only (not on the downloaded Unity)
if(MSVC)
  set(M3_WARNINGS /W4 /D_CRT_SECURE_NO_WARNINGS)
else()
  set(M3_WARNINGS -Wall -Wextra)
endif()

# ---- the hardware-free core: contract layer + control logic (the firmware links the same files)
file(GLOB M3_CORE_SOURCES CONFIGURE_DEPENDS src/core/contract/*.c src/core/m3_core/*.c)
add_library(m3_core STATIC ${M3_CORE_SOURCES})
target_include_directories(m3_core PUBLIC src/core/contract src/core/m3_core)
target_compile_options(m3_core PRIVATE ${M3_WARNINGS})
if(NOT MSVC)
  target_link_libraries(m3_core PUBLIC m)
endif()

# ---- the virtual board: the core behind a byte-stream interface, for the HIL scenarios
add_library(vboard_core STATIC standins/vboard/vboard_core.c)
target_include_directories(vboard_core PUBLIC standins/vboard)
target_link_libraries(vboard_core PUBLIC m3_core)
target_compile_options(vboard_core PRIVATE ${M3_WARNINGS})

# ---- the HIL run: simulated rig, M4 and M5 stand-ins, virtual or real board; see standins/hil/hil_run.h
add_library(m3_hil_run STATIC standins/hil/hil_run.c standins/hil/hil_link.c standins/hil/hil_rig.c
  standins/hil/hil_op.c standins/hil/hil_game.c standins/hil/hil_plot.c standins/common/udp.c
  standins/common/serial.c standins/common/host.c)
target_include_directories(m3_hil_run PUBLIC standins/hil standins/m2 standins/common)
target_link_libraries(m3_hil_run PUBLIC vboard_core)
target_compile_options(m3_hil_run PRIVATE ${M3_WARNINGS})
if(WIN32)
  target_link_libraries(m3_hil_run PUBLIC ws2_32 winmm)
else()
  find_package(Threads REQUIRED)
  target_link_libraries(m3_hil_run PUBLIC Threads::Threads)
endif()
if(MINGW) # MinGW's default printf (msvcrt) has no %llu; this one has
  target_compile_definitions(m3_hil_run PRIVATE __USE_MINGW_ANSI_STDIO=1)
endif()
add_executable(m3_hil standins/hil/m3_hil.c) # one run
target_link_libraries(m3_hil PRIVATE m3_hil_run)
target_compile_options(m3_hil PRIVATE ${M3_WARNINGS})
add_executable(m3_verify standins/hil/m3_verify.c) # the suites and their reports
target_link_libraries(m3_verify PRIVATE m3_hil_run)
target_compile_options(m3_verify PRIVATE ${M3_WARNINGS})
if(MINGW)
  target_compile_definitions(m3_verify PRIVATE __USE_MINGW_ANSI_STDIO=1)
endif()

# ---- UDP console for the real board: status, commands and acks, see standins/hil/m3_console.c
add_executable(m3_console standins/hil/m3_console.c standins/hil/console_cmd.c)
target_link_libraries(m3_console PRIVATE m3_hil_run)
target_compile_options(m3_console PRIVATE ${M3_WARNINGS})
if(NOT WIN32) # the virtual board behind pseudo serial ports, to try --board without hardware
  add_executable(m3_fake_board standins/vboard/fake_board.c)
  target_link_libraries(m3_fake_board PRIVATE m3_hil_run)
  target_compile_options(m3_fake_board PRIVATE ${M3_WARNINGS})
endif()

# ---- the live panel: a window drawn with raylib (downloaded and built here, zlib licence)
option(M3_PANEL "build the live panel m3_panel" ON)
if(M3_PANEL AND UNIX AND NOT APPLE)
  find_package(X11 QUIET)
  find_package(OpenGL QUIET)
  if(NOT (X11_Xrandr_FOUND AND X11_Xinerama_FOUND AND X11_Xcursor_FOUND AND X11_Xi_FOUND AND OPENGL_FOUND))
    set(M3_PANEL OFF)
    message(WARNING "m3_panel is not built. Install: libgl1-mesa-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev")
  endif()
endif()
if(M3_PANEL AND MINGW AND CMAKE_C_COMPILER_VERSION VERSION_LESS 8)
  set(M3_PANEL OFF) # its Windows headers are too old for raylib
  message(WARNING "m3_panel is not built: it needs Visual Studio or MinGW-w64 gcc 8+")
endif()
if(M3_PANEL)
  include(FetchContent)
  set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(raylib # the archive: a git clone of raylib takes minutes
    URL https://github.com/raysan5/raylib/archive/refs/tags/5.5.tar.gz
    URL_HASH SHA256=aea98ecf5bc5c5e0b789a76de0083a21a70457050ea4cc2aec7566935f5e258e
    SYSTEM)
  FetchContent_MakeAvailable(raylib)
  if(NOT MSVC) # raylib's own warnings are not ours to fix
    target_compile_options(raylib PRIVATE -w)
    if(TARGET glfw)
      target_compile_options(glfw PRIVATE -w)
    endif()
  endif()
  add_executable(m3_panel standins/hil/m3_panel.c)
  target_link_libraries(m3_panel PRIVATE m3_hil_run raylib)
  target_compile_options(m3_panel PRIVATE ${M3_WARNINGS})
endif()

# ---- gain tuning over +-30 % plant models (R3.9), prints the table
add_executable(m3_tune standins/tuning/tune_gains.c)
target_include_directories(m3_tune PRIVATE standins/m2)
target_link_libraries(m3_tune PRIVATE m3_core)
target_compile_options(m3_tune PRIVATE ${M3_WARNINGS})

# ---- native tests: one Unity program per folder in tests/native, the same as `pio test -e native`
include(FetchContent)
FetchContent_Declare(unity
  URL https://github.com/ThrowTheSwitch/Unity/archive/refs/tags/v2.6.1.tar.gz
  URL_HASH SHA256=b41a66d45a6b99758fb3202ace6178177014d52fc524bf1f72687d93e9867292
  SYSTEM)
FetchContent_MakeAvailable(unity)
target_compile_definitions(unity PUBLIC UNITY_SUPPORT_64)
set_property(TARGET unity PROPERTY COMPILE_OPTIONS "") # Unity's own /Wall and its warnings are not ours

file(GLOB M3_TEST_DIRS LIST_DIRECTORIES true CONFIGURE_DEPENDS tests/native/test_*)
foreach(dir IN LISTS M3_TEST_DIRS)
  if(NOT IS_DIRECTORY ${dir})
    continue()
  endif()
  get_filename_component(name ${dir} NAME)
  file(GLOB sources CONFIGURE_DEPENDS ${dir}/*.c)
  add_executable(${name} ${sources})
  target_link_libraries(${name} PRIVATE m3_core unity)
  target_compile_options(${name} PRIVATE ${M3_WARNINGS})
  add_test(NAME ${name} COMMAND ${name})
  list(APPEND M3_TESTS ${name})
endforeach()

# ---- tests of the computer-side tools (not on the ESP32, so not in tests/native)
foreach(name test_console test_hil)
  add_executable(${name} tests/host/${name}/${name}.c)
  target_link_libraries(${name} PRIVATE m3_hil_run unity)
  target_compile_options(${name} PRIVATE ${M3_WARNINGS})
  add_test(NAME ${name} COMMAND ${name})
  list(APPEND M3_TESTS ${name})
endforeach()
target_sources(test_console PRIVATE standins/hil/console_cmd.c)

# ---- the report by requirement (R3.13): unit tests and every HIL scenario on the virtual board
list(JOIN M3_TESTS "," M3_TEST_LIST)
target_compile_definitions(m3_verify PRIVATE M3_UNIT_TESTS="${M3_TEST_LIST}")
set(M3_REPORTS ${CMAKE_CURRENT_BINARY_DIR}/reports)
add_test(NAME verify_software COMMAND m3_verify software --tests $<TARGET_FILE_DIR:m3_verify> --output-dir ${M3_REPORTS})
add_test(NAME verify_safety COMMAND m3_verify safety --output-dir ${M3_REPORTS})
add_test(NAME verify_performance COMMAND m3_verify performance --output-dir ${M3_REPORTS})
set_tests_properties(verify_software verify_safety verify_performance PROPERTIES
  WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
