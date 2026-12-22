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

# ---- the HIL simulator in C (virtual board; every scenario but manual so far), see standins/hil/m3_hil.c
add_executable(m3_hil standins/hil/m3_hil.c standins/hil/hil_rig.c standins/hil/hil_op.c standins/hil/hil_game.c)
target_include_directories(m3_hil PRIVATE standins/hil standins/m2)
target_link_libraries(m3_hil PRIVATE vboard_core)
target_compile_options(m3_hil PRIVATE ${M3_WARNINGS})
if(MINGW) # MinGW's default printf (msvcrt) has no %lld; this one has
  target_compile_definitions(m3_hil PRIVATE __USE_MINGW_ANSI_STDIO=1)
endif()

# ---- UDP console for the real board: status, commands and acks, see standins/hil/m3_console.c
add_executable(m3_console standins/hil/m3_console.c standins/hil/console_cmd.c standins/hil/hil_op.c
  standins/hil/hil_rig.c standins/common/udp.c)
target_include_directories(m3_console PRIVATE standins/hil standins/m2 standins/common)
target_link_libraries(m3_console PRIVATE m3_core)
target_compile_options(m3_console PRIVATE ${M3_WARNINGS})
if(WIN32)
  target_link_libraries(m3_console PRIVATE ws2_32)
else()
  find_package(Threads REQUIRED)
  target_link_libraries(m3_console PRIVATE Threads::Threads)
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
endforeach()

# ---- tests of the computer-side tools (not on the ESP32, so not in tests/native)
add_executable(test_console tests/host/test_console/test_console.c standins/hil/console_cmd.c
  standins/hil/hil_op.c standins/hil/hil_rig.c)
target_include_directories(test_console PRIVATE standins/hil standins/m2)
target_link_libraries(test_console PRIVATE m3_core unity)
target_compile_options(test_console PRIVATE ${M3_WARNINGS})
add_test(NAME test_console COMMAND test_console)

# ---- HIL runs on the virtual board, the same inputs as the Python tests (tests/python/test_hil_virtual.py)
set(M3_HIL_OUT ${CMAKE_CURRENT_BINARY_DIR}/hil)
file(MAKE_DIRECTORY ${M3_HIL_OUT})
add_test(NAME hil_start_and_status COMMAND m3_hil --scenario hold --duration 6 --settle 4 --seed 9
  --output-dir ${M3_HIL_OUT})
add_test(NAME hil_hold_bad_data COMMAND m3_hil --scenario hold --duration 35 --settle 15 --noise-mm 5
  --drop 0.05 --seed 7 --output-dir ${M3_HIL_OUT})
add_test(NAME hil_step COMMAND m3_hil --scenario step --duration 30 --settle 15 --seed 13 --output-dir ${M3_HIL_OUT})
add_test(NAME hil_targets COMMAND m3_hil --scenario targets --duration 40 --settle 15 --max-delay 0.150
  --seed 10 --output-dir ${M3_HIL_OUT})
add_test(NAME hil_commands COMMAND m3_hil --scenario commands --duration 18 --settle 15 --seed 11
  --output-dir ${M3_HIL_OUT})
# the game board played by a script (contract Section 8, T3.10)
add_test(NAME hil_game COMMAND m3_hil --scenario game --seed 21 --output-dir ${M3_HIL_OUT})
# failures at 10 s, cause cleared at 11 s, Reset and Start at 12 s (R3.2, R3.5, R3.6, R3.11)
foreach(sc camera_loss bridged_only repeated_frame m2_restart m1_fault estop fan_state_lost)
  add_test(NAME hil_${sc} COMMAND m3_hil --scenario ${sc} --duration 16 --fault-at 10 --seed 12
    --output-dir ${M3_HIL_OUT})
endforeach()
