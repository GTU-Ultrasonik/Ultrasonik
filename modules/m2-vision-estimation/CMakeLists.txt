# M2: vision and height estimation, hand following, and their tests (C++17, OpenCV).
#   cmake --workflow --preset default      configures, builds and tests; run it in this folder
cmake_minimum_required(VERSION 3.20)
project(ultrasonik_m2 C CXX)
enable_testing()

set(M2_DIR ${CMAKE_CURRENT_SOURCE_DIR})
set(M2_SHARED ${M2_DIR}/../../shared/contract)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()
set(CMAKE_C_STANDARD 99)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
  add_compile_options(/W4 /utf-8 /D_CRT_SECURE_NO_WARNINGS)
else()
  add_compile_options(-Wall -Wextra -Wno-format-truncation)
endif()

# ---- the contract's C library; its tables are made from shared/contract/schemas/contract.json
set(M2_TABLES ${CMAKE_CURRENT_BINARY_DIR}/contract_tables)
file(MAKE_DIRECTORY ${M2_TABLES})
add_executable(m2_contract_gen contract/uc_gen.c contract/uc_json.c)
target_include_directories(m2_contract_gen PRIVATE contract)
add_custom_command(
  OUTPUT ${M2_TABLES}/uc_tables.c ${M2_TABLES}/uc_tables.h
  COMMAND m2_contract_gen ${M2_SHARED}/schemas/contract.json ${M2_TABLES}
  DEPENDS m2_contract_gen ${M2_SHARED}/schemas/contract.json
  COMMENT "Generating C tables from contract.json")
add_library(m2_contract STATIC contract/uc_json.c contract/uc_msg.c
  ${M2_TABLES}/uc_tables.c ${M2_TABLES}/uc_tables.h)
target_include_directories(m2_contract PUBLIC contract ${M2_TABLES} ${M2_SHARED}/cpp)
if(NOT MSVC)
  target_link_libraries(m2_contract PUBLIC m)
  target_link_libraries(m2_contract_gen PRIVATE m)
endif()

# ---- OpenCV: Ubuntu `libopencv-dev`, macOS `brew install opencv`
find_package(OpenCV REQUIRED)
set(M2_OPENCV)
foreach(part core imgproc imgcodecs videoio highgui geometry)  # geometry: only in OpenCV 5
  if(TARGET opencv_${part})
    list(APPEND M2_OPENCV opencv_${part})
  endif()
endforeach()
if(NOT M2_OPENCV)
  set(M2_OPENCV ${OpenCV_LIBS})
endif()
message(STATUS "OpenCV ${OpenCV_VERSION}: ${M2_OPENCV}")

# ---- the module and its one program
find_package(Threads REQUIRED)
add_library(m2_core STATIC src/common.cpp src/config.cpp src/messages.cpp src/detect.cpp
  src/calibration.cpp src/estimator.cpp src/hand.cpp src/synth.cpp src/capture.cpp src/platform.cpp
  src/delay.cpp
  src/pipeline.cpp src/view.cpp)
target_include_directories(m2_core PUBLIC src)
target_include_directories(m2_core SYSTEM PUBLIC ${OpenCV_INCLUDE_DIRS})
target_compile_definitions(m2_core PUBLIC M2_MODULE_DIR="${M2_DIR}")
target_link_libraries(m2_core PUBLIC m2_contract ${M2_OPENCV} Threads::Threads)
if(WIN32)
  target_link_libraries(m2_core PUBLIC ws2_32)
endif()

add_executable(m2 src/main.cpp src/bench.cpp standins/standins.cpp)
target_link_libraries(m2 PRIVATE m2_core)

# ---- tests: one program, one ctest entry per requirement group
add_executable(test_m2 tests/test_m2.cpp tests/report.cpp)
target_link_libraries(test_m2 PRIVATE m2_core)
target_compile_definitions(test_m2 PRIVATE M2_PROGRAM="$<TARGET_FILE:m2>")
add_dependencies(test_m2 m2)
add_test(NAME m2 COMMAND test_m2)
set_tests_properties(m2 PROPERTIES TIMEOUT 900)
