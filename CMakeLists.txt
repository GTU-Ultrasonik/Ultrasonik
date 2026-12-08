# Ultrasonik: every C/C++ part of the project that builds on the computer.
#   cmake --workflow --preset default      configure, build and run every test
cmake_minimum_required(VERSION 3.20)
project(ultrasonik C CXX)
enable_testing()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
if(MSVC)
  add_compile_options(/W4 /utf-8 /D_CRT_SECURE_NO_WARNINGS)
else()
  add_compile_options(-Wall -Wextra -Wno-format-truncation)
endif()

add_subdirectory(shared/contract)
add_subdirectory(modules/m5-gateway-dashboard-game)
