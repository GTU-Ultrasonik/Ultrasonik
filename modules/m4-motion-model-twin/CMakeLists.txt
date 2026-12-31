# M4: trajectory generator, model fit, ghost ball, digital twin and their tests (C++17).
#   cmake --workflow --preset default      configures, builds and tests; run it in this folder
cmake_minimum_required(VERSION 3.20)
project(ultrasonik_m4 C CXX)
enable_testing()

set(M4_DIR ${CMAKE_CURRENT_SOURCE_DIR})
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()
set(CMAKE_C_STANDARD 99)
set(CMAKE_CXX_STANDARD 17)
if(MSVC)
  add_compile_options(/W4 /utf-8 /D_CRT_SECURE_NO_WARNINGS)
else()
  add_compile_options(-Wall -Wextra -Wno-format-truncation)
endif()

set(M4_APP_SOURCES app/app.cpp app/remote.cpp twin/scene.cpp twin/text.cpp twin/rig.cpp src/net.cpp
  src/messages.cpp src/config.cpp src/model.cpp)
# raylib for the twin and the phone app: the release archive (42 MB) instead of a git clone, which
# fetches about 260 MB even when shallow. The hash makes sure it is that release.
set(M4_RAYLIB_ARCHIVE https://github.com/raysan5/raylib/archive/refs/tags/5.5.tar.gz)
set(M4_RAYLIB_SHA256 aea98ecf5bc5c5e0b789a76de0083a21a70457050ea4cc2aec7566935f5e258e)

if(ANDROID)  # only the phone app; the desktop build is the rest of this file
  include(app/android/android.cmake)
  return()
endif()

# ---- the contract's C library; its tables are made from shared/contract/schemas/contract.json
set(M4_CONTRACT ${M4_DIR}/contract)
set(M4_SCHEMA ${M4_DIR}/../../shared/contract/schemas/contract.json)
set(M4_TABLES ${CMAKE_CURRENT_BINARY_DIR}/contract_tables)
file(MAKE_DIRECTORY ${M4_TABLES})
add_executable(m4_contract_gen contract/uc_gen.c contract/uc_json.c)
target_include_directories(m4_contract_gen PRIVATE contract)
add_custom_command(
  OUTPUT ${M4_TABLES}/uc_tables.c ${M4_TABLES}/uc_tables.h
  COMMAND m4_contract_gen ${M4_SCHEMA} ${M4_TABLES}
  DEPENDS m4_contract_gen ${M4_SCHEMA}
  COMMENT "Generating C tables from contract.json")
add_library(m4_contract STATIC contract/uc_json.c contract/uc_msg.c contract/uc_files.c
  ${M4_TABLES}/uc_tables.c ${M4_TABLES}/uc_tables.h)
target_include_directories(m4_contract PUBLIC contract ${M4_TABLES})
if(NOT MSVC)
  target_link_libraries(m4_contract PUBLIC m)
endif()

# ---- the m4 program

add_library(m4_core STATIC src/model.cpp src/config.cpp src/messages.cpp src/trajectory.cpp
  src/ghost.cpp src/fitting.cpp src/rig_log.cpp src/programs.cpp src/board.cpp
  src/net.cpp standins/simulation.cpp)
target_include_directories(m4_core PUBLIC src standins)
target_compile_features(m4_core PUBLIC cxx_std_17)
target_compile_definitions(m4_core PUBLIC M4_MODULE_DIR="${M4_DIR}")
find_package(Threads REQUIRED)
target_link_libraries(m4_core PUBLIC m4_contract Threads::Threads)
if(WIN32)
  target_link_libraries(m4_core PUBLIC ws2_32 winmm)
endif()

add_executable(m4 src/main.cpp)
target_link_libraries(m4 PRIVATE m4_core)

# ---- the 3D twin: a window drawn with raylib (downloaded and built here, zlib licence)
add_library(m4_rig STATIC twin/rig.cpp)
target_include_directories(m4_rig PUBLIC twin)
target_link_libraries(m4_rig PUBLIC m4_core)
set(M4_CAN_DRAW TRUE)
if(UNIX AND NOT APPLE)
  find_package(X11 QUIET)
  find_package(OpenGL QUIET)
  if(NOT (X11_Xrandr_FOUND AND X11_Xinerama_FOUND AND X11_Xcursor_FOUND AND X11_Xi_FOUND AND OPENGL_FOUND))
    set(M4_CAN_DRAW FALSE)
    message(WARNING "The 3D twin is not built. Install: libgl1-mesa-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev")
  endif()
endif()
if(M4_CAN_DRAW)
  include(FetchContent)
  set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(raylib URL ${M4_RAYLIB_ARCHIVE} URL_HASH SHA256=${M4_RAYLIB_SHA256}
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE SYSTEM)
  FetchContent_MakeAvailable(raylib)
  if(NOT MSVC)  # raylib's own warnings are not ours to fix
    target_compile_options(raylib PRIVATE -w)
    if(TARGET glfw)
      target_compile_options(glfw PRIVATE -w)
    endif()
  endif()
  add_executable(m4_twin twin/twin.cpp twin/scene.cpp twin/panel.cpp twin/text.cpp)
  target_link_libraries(m4_twin PRIVATE m4_rig raylib)

  # ---- the phone app, as a window on this computer; the Android version is in app/android
  add_executable(m4_app ${M4_APP_SOURCES})
  target_include_directories(m4_app PRIVATE src twin app)
  target_compile_definitions(m4_app PRIVATE M4_MODULE_DIR="${M4_DIR}")
  target_link_libraries(m4_app PRIVATE m4_contract raylib Threads::Threads)
  if(WIN32)
    target_link_libraries(m4_app PRIVATE ws2_32 winmm)
  endif()
endif()

# ---- the twin for a browser page: C++ compiled to WebAssembly with clang, as M5 does it (no
# Emscripten). Output: build/web/twin/ with twin.js and twin.wasm.
find_program(M4_CLANG NAMES clang++ clang++-18 clang++-17 clang++-16 clang++-15 clang)
if(M4_CLANG)
  get_filename_component(M4_CLANG_DIR ${M4_CLANG} REALPATH)
  get_filename_component(M4_CLANG_DIR ${M4_CLANG_DIR} DIRECTORY)
  find_program(M4_WASM_LD NAMES wasm-ld wasm-ld-18 wasm-ld-17 wasm-ld-16 wasm-ld-15 HINTS ${M4_CLANG_DIR})
endif()
set(M4_WEB ${CMAKE_CURRENT_BINARY_DIR}/web/twin)
if(M4_CLANG AND M4_WASM_LD)
  add_executable(m4_write_parts twin/web/write_parts.cpp)
  target_link_libraries(m4_write_parts PRIVATE m4_rig)
  set(M4_WASM_FLAGS --target=wasm32 -O2 -ffreestanding -nostdlib -DUJ_FREESTANDING -Wall -Wextra -Werror -I${M4_CONTRACT})
  add_custom_command(
    OUTPUT ${M4_WEB}/twin.wasm ${M4_WEB}/twin.js
    COMMAND ${CMAKE_COMMAND} -E make_directory ${M4_WEB}
    COMMAND m4_write_parts ${CMAKE_CURRENT_BINARY_DIR}/twin_parts.h
    COMMAND ${M4_CLANG} ${M4_WASM_FLAGS} -x c -std=c99 -c ${M4_CONTRACT}/uc_json.c -o ${CMAKE_CURRENT_BINARY_DIR}/uc_json.wasm.o
    COMMAND ${M4_CLANG} ${M4_WASM_FLAGS} -x c++ -std=c++17 -fno-exceptions -fno-rtti -fno-threadsafe-statics -fvisibility=hidden
            -I${M4_DIR}/twin -I${CMAKE_CURRENT_BINARY_DIR} -c ${M4_DIR}/twin/web/twin_wasm.cpp
            -o ${CMAKE_CURRENT_BINARY_DIR}/twin_wasm.o
    COMMAND ${M4_CLANG} --target=wasm32 -nostdlib -Wl,--no-entry -Wl,--export-dynamic -Wl,--strip-all -o ${M4_WEB}/twin.wasm
            ${CMAKE_CURRENT_BINARY_DIR}/twin_wasm.o ${CMAKE_CURRENT_BINARY_DIR}/uc_json.wasm.o
    COMMAND ${CMAKE_COMMAND} -E copy ${M4_DIR}/twin/web/twin.js ${M4_DIR}/twin/fonts/texgyreheros-regular.otf
            ${M4_DIR}/twin/fonts/texgyreheros-bold.otf ${M4_DIR}/twin/fonts/GUST-FONT-LICENSE.txt ${M4_WEB}
    DEPENDS m4_write_parts twin/web/twin_wasm.cpp twin/web/twin.js twin/colours.hpp twin/shapes.hpp twin/shading.hpp twin/bake.hpp twin/hand.hpp config/dimension_sheet.json
            ${M4_CONTRACT}/uc_json.c ${M4_CONTRACT}/uc_json.h
    COMMENT "Building the browser twin (C++ -> WebAssembly)")
  add_custom_target(m4_twin_web ALL DEPENDS ${M4_WEB}/twin.wasm)
else()
  message(WARNING "clang or wasm-ld not found: the browser twin (WebAssembly) is not built. Install LLVM/clang and lld.")
endif()

# ---- tests; the m4 test writes reports/test_report.md
add_executable(test_m4 tests/test_m4.cpp app/remote.cpp)
target_include_directories(test_m4 PRIVATE app)
target_link_libraries(test_m4 PRIVATE m4_rig)
# R4.6 is checked on the flights of the real rig.
file(ARCHIVE_EXTRACT INPUT ${M4_DIR}/reports/archive/2026-12-30_rig_flights.tar.gz
  DESTINATION ${CMAKE_CURRENT_BINARY_DIR}/rig_flights)
target_compile_definitions(test_m4 PRIVATE M4_RIG_FLIGHTS="${CMAKE_CURRENT_BINARY_DIR}/rig_flights")
add_test(NAME m4 COMMAND test_m4)
set_tests_properties(m4 PROPERTIES RUN_SERIAL TRUE)
if(TARGET m4_twin)  # R4.11 starts the twin and measures its drawing speed
  set_tests_properties(m4 PROPERTIES ENVIRONMENT "M4_TWIN=$<TARGET_FILE:m4_twin>")
endif()
