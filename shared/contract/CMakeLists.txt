# Ultrasonik shared message contract (C/C++).
#   uc_gen        build tool: schemas/contract.json -> uc_tables.h / uc_tables.c
#   ultrasonik_contract  static library: JSON codec, message validation, file formats
#   uc_validate   command-line validator for every module's tests
#   test_contract, test_contract_cpp, test_contract_c99  (T5.1)
cmake_minimum_required(VERSION 3.20)
project(ultrasonik_contract C CXX)
enable_testing()

set(UC_DIR ${CMAKE_CURRENT_SOURCE_DIR})
set(UC_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${UC_GEN_DIR})

add_executable(uc_gen c/tools/uc_gen.c c/uc_json.c)
target_include_directories(uc_gen PRIVATE c)

# cross builds (e.g. a Windows build on Linux) run the generator built for the host
if(CMAKE_CROSSCOMPILING AND UC_HOST_GEN)
  set(UC_GEN_CMD ${UC_HOST_GEN})
else()
  set(UC_GEN_CMD uc_gen)
endif()
add_custom_command(
  OUTPUT ${UC_GEN_DIR}/uc_tables.c ${UC_GEN_DIR}/uc_tables.h
  COMMAND ${UC_GEN_CMD} ${UC_DIR}/schemas/contract.json ${UC_GEN_DIR}
  DEPENDS uc_gen ${UC_DIR}/schemas/contract.json
  COMMENT "Generating C tables from contract.json")
add_custom_target(uc_tables DEPENDS ${UC_GEN_DIR}/uc_tables.c ${UC_GEN_DIR}/uc_tables.h)

add_library(ultrasonik_contract STATIC
  c/uc_json.c c/uc_msg.c c/uc_files.c ${UC_GEN_DIR}/uc_tables.c)
add_dependencies(ultrasonik_contract uc_tables)
target_include_directories(ultrasonik_contract PUBLIC c cpp ${UC_GEN_DIR})
if(NOT MSVC)
  target_link_libraries(ultrasonik_contract PUBLIC m)
endif()

add_executable(uc_validate c/tools/uc_validate.c)
target_link_libraries(uc_validate PRIVATE ultrasonik_contract)
add_executable(uc_make_vectors c/tools/uc_make_vectors.c)
target_link_libraries(uc_make_vectors PRIVATE ultrasonik_contract)

if(BUILD_TESTING OR NOT DEFINED BUILD_TESTING)
  add_executable(test_contract tests/test_contract.c)
  target_link_libraries(test_contract PRIVATE ultrasonik_contract)
  add_executable(test_contract_cpp tests/test_contract_cpp.cpp)
  target_include_directories(test_contract_cpp PRIVATE cpp)
  target_link_libraries(test_contract_cpp PRIVATE ultrasonik_contract)
  set_target_properties(test_contract_cpp PROPERTIES CXX_STANDARD 17)
  add_executable(test_contract_c99 tests/test_contract_c.c)
  target_include_directories(test_contract_c99 PRIVATE cpp)
  set_target_properties(test_contract_c99 PROPERTIES C_STANDARD 99)
  add_test(NAME contract_c COMMAND test_contract ${UC_DIR}/test_vectors ${UC_DIR}/../..)
  add_test(NAME contract_cpp COMMAND test_contract_cpp ${UC_DIR}/test_vectors/vectors.json)
  add_test(NAME contract_c99 COMMAND test_contract_c99)
  if(DEFINED M5_RESULTS)
    set_tests_properties(contract_c contract_cpp contract_c99 PROPERTIES
      ENVIRONMENT "M5_RESULTS=${M5_RESULTS}" DEPENDS m5_clean RUN_SERIAL TRUE)
  endif()
endif()
