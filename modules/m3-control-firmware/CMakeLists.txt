# M3: the control core (C11), the virtual board, the gain tuning and the native tests.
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
add_executable(vboard standins/vboard/vboard.c)
target_link_libraries(vboard PRIVATE vboard_core)
target_compile_options(vboard PRIVATE ${M3_WARNINGS})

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
endforeach()
