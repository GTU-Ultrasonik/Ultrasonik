# M1: the control core (C11), the computer-side tools in the program m1 (C++17) and all tests.
#   cmake --workflow --preset default      configures, builds and tests; run it in this folder
# The ESP32 firmware itself is built with PlatformIO (platformio.ini: esp32, esp32_simblower); this file builds
# everything that runs on a computer, from the same core sources.
cmake_minimum_required(VERSION 3.25)
project(ultrasonik_m1 C CXX)
enable_testing()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# our warnings, on our targets only (not on the downloaded libraries)
if(MSVC)
  set(M1_WARNINGS /W4 /utf-8 /D_CRT_SECURE_NO_WARNINGS)
else()
  set(M1_WARNINGS -Wall -Wextra)
endif()

# ---- the hardware-free core (the firmware links the same files) and the bench with the simulated blower
file(GLOB M1_CORE_SOURCES CONFIGURE_DEPENDS src/core/contract/*.c src/core/m1_core/*.c src/core/m1_bench/*.c)
add_library(m1_core STATIC ${M1_CORE_SOURCES})
target_include_directories(m1_core PUBLIC src/core/contract src/core/m1_core src/core/m1_bench)
target_compile_options(m1_core PRIVATE ${M1_WARNINGS})
if(NOT MSVC)
  target_link_libraries(m1_core PUBLIC m)
endif()

# ---- the tools
find_package(Threads REQUIRED)
add_library(m1_tools STATIC tools/link.cpp tools/serial.cpp tools/plot.cpp tools/dataset.cpp tools/characterize.cpp
  tools/live.cpp tools/cli.cpp)
target_include_directories(m1_tools PUBLIC tools standins)
target_link_libraries(m1_tools PUBLIC m1_core Threads::Threads)
target_compile_definitions(m1_tools PRIVATE M1_MODULE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(m1_tools PRIVATE ${M1_WARNINGS})
if(WIN32)
  target_link_libraries(m1_tools PUBLIC ws2_32 winmm)
  target_compile_definitions(m1_tools PUBLIC NOMINMAX) # windows.h defines no min and max
endif()

add_executable(m1 tools/main.cpp tools/demo.cpp tools/manual.cpp tools/report.cpp tools/window.cpp)
target_link_libraries(m1 PRIVATE m1_tools)
target_compile_options(m1 PRIVATE ${M1_WARNINGS})
if(MINGW) # the programs start without MinGW's own DLLs on the PATH
  target_link_options(m1 PRIVATE -static)
endif()

# ---- the window of m1 demo and m1 manual, drawn with raylib (downloaded and built here, zlib licence)
option(M1_WINDOW "live window for m1 demo and m1 manual" ON)
if(M1_WINDOW AND UNIX AND NOT APPLE)
  find_package(X11 QUIET)
  find_package(OpenGL QUIET)
  if(NOT (X11_Xrandr_FOUND AND X11_Xinerama_FOUND AND X11_Xcursor_FOUND AND X11_Xi_FOUND AND OPENGL_FOUND))
    set(M1_WINDOW OFF)
    message(WARNING "m1 is built without its window. Install: libgl1-mesa-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev")
  endif()
endif()
if(M1_WINDOW AND MINGW AND CMAKE_C_COMPILER_VERSION VERSION_LESS 8)
  set(M1_WINDOW OFF) # its Windows headers are too old for raylib
  message(WARNING "m1 is built without its window: it needs Visual Studio or MinGW-w64 gcc 8+")
endif()
include(FetchContent)
if(M1_WINDOW)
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
  target_link_libraries(m1 PRIVATE raylib)
  target_compile_definitions(m1 PRIVATE M1_HAS_WINDOW)
endif()

# ---- native tests: one Unity program per folder in tests/native, the same as `pio test -e native`
FetchContent_Declare(unity
  URL https://github.com/ThrowTheSwitch/Unity/archive/refs/tags/v2.6.1.tar.gz
  URL_HASH SHA256=b41a66d45a6b99758fb3202ace6178177014d52fc524bf1f72687d93e9867292
  SYSTEM)
FetchContent_MakeAvailable(unity)
target_compile_definitions(unity PUBLIC UNITY_INCLUDE_DOUBLE)
set_property(TARGET unity PROPERTY COMPILE_OPTIONS "") # Unity's own warnings are not ours

file(GLOB M1_TEST_DIRS LIST_DIRECTORIES true CONFIGURE_DEPENDS tests/native/test_*)
foreach(dir IN LISTS M1_TEST_DIRS)
  if(NOT IS_DIRECTORY ${dir})
    continue()
  endif()
  get_filename_component(name ${dir} NAME)
  file(GLOB sources CONFIGURE_DEPENDS ${dir}/*.c)
  add_executable(${name} ${sources})
  target_link_libraries(${name} PRIVATE m1_core unity)
  list(APPEND M1_TESTS ${name})
endforeach()

# ---- tests of the tools (not on the ESP32, so not in tests/native)
add_executable(test_tools tests/tools/test_tools.cpp)
target_link_libraries(test_tools PRIVATE m1_tools unity)
list(APPEND M1_TESTS test_tools)

foreach(name IN LISTS M1_TESTS)
  target_compile_options(${name} PRIVATE ${M1_WARNINGS})
  if(MINGW)
    target_link_options(${name} PRIVATE -static)
  endif()
  add_test(NAME ${name} COMMAND ${name})
endforeach()

# ---- the report by requirement (R1.13), reports/generated/
list(JOIN M1_TESTS "," M1_TEST_LIST)
target_compile_definitions(m1 PRIVATE M1_TEST_PROGRAMS="${M1_TEST_LIST}" M1_TEST_FOLDER="$<TARGET_FILE_DIR:test_tools>"
  M1_COMPILER="${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
add_dependencies(m1 ${M1_TESTS})
add_test(NAME report COMMAND m1 report)
