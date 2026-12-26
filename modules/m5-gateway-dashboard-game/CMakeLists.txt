# M5: gateway, stand-ins, tools, dashboard (WebAssembly) and the game board's native parts.
set(M5_DIR ${CMAKE_CURRENT_SOURCE_DIR})
set(M5_WEB_DIR ${CMAKE_BINARY_DIR}/web)

add_library(m5_common STATIC src/common/ev.c src/common/wsproto.c src/common/serial.c src/common/wsclient.c
  src/common/raster.c src/common/font_data.c)
target_include_directories(m5_common PUBLIC src/common)
if(WIN32)
  target_link_libraries(m5_common PUBLIC ws2_32 winmm)
endif()

add_library(m5_gateway STATIC src/gateway/gw_core.c src/gateway/gw_log.c src/gateway/gw_server.c
  src/gateway/gw_trace.c)
target_include_directories(m5_gateway PUBLIC src/gateway)
target_link_libraries(m5_gateway PUBLIC m5_common ultrasonik_contract)
target_compile_definitions(m5_gateway PRIVATE GW_MODULE_DIR="${M5_DIR}" GW_DEFAULT_WEB_DIR="${M5_WEB_DIR}")

add_executable(gateway src/gateway/gateway_main.c)
target_link_libraries(gateway PRIVATE m5_gateway)

add_library(m5_mock STATIC standins/mock.c)
target_include_directories(m5_mock PUBLIC standins)
target_link_libraries(m5_mock PUBLIC m5_common ultrasonik_contract)

add_executable(mock_modules standins/mock_modules_main.c)
target_link_libraries(mock_modules PRIVATE m5_mock)
add_executable(dev_stack standins/dev_stack.c)
target_link_libraries(dev_stack PRIVATE m5_mock m5_gateway)

# zone game: the board's logic (also built for the ESP32 by PlatformIO) and the virtual board
add_library(game_core STATIC src/game/core/game_core.c standins/vgame/vgame.c)
target_include_directories(game_core PUBLIC src/game/core standins/vgame ${CMAKE_SOURCE_DIR}/shared/contract/cpp)
target_link_libraries(m5_mock PUBLIC game_core)
add_executable(board_script standins/board_script.c)
target_link_libraries(board_script PRIVATE game_core m5_common)
if(NOT MSVC)
  target_link_libraries(board_script PRIVATE m)
endif()

add_executable(watch standins/watch.c)
target_link_libraries(watch PRIVATE m5_common ultrasonik_contract)

add_executable(trace src/gateway/trace.c)
target_link_libraries(trace PRIVATE m5_gateway)

add_executable(record_demo_session standins/record_demo_session.c)
target_link_libraries(record_demo_session PRIVATE m5_mock m5_gateway)
target_compile_definitions(record_demo_session PRIVATE GW_MODULE_DIR="${M5_DIR}")

# Studio shares the same C core with the native tests.
add_library(dash_native STATIC src/dashboard/dash.c)
target_include_directories(dash_native PUBLIC src/dashboard)
target_link_libraries(dash_native PUBLIC m5_common ultrasonik_contract)

set(M5_STUDIO ${M5_DIR}/src/dashboard/studio)
# Remove superseded M5 output when reusing a pre-Studio build directory.
file(REMOVE ${M5_WEB_DIR}/classic.html ${M5_WEB_DIR}/dashboard.js ${M5_WEB_DIR}/dashboard.wasm
            ${M5_WEB_DIR}/core.js ${M5_WEB_DIR}/charts.js)
set(M5_ASSETS index.html studio.css studio.js viewer.js)
foreach(asset IN LISTS M5_ASSETS)
  configure_file(${M5_STUDIO}/${asset} ${M5_WEB_DIR}/${asset} COPYONLY)
endforeach()
find_program(M5_CLANG NAMES clang clang-18 clang-17 clang-16 clang-15)
set(M5_WASM_SRC
  ${M5_STUDIO}/studio.c ${M5_STUDIO}/plots.c ${M5_STUDIO}/camera.c
  ${M5_DIR}/src/dashboard/dash_wasm.c ${M5_DIR}/src/dashboard/dash.c
  ${M5_DIR}/src/common/raster.c ${M5_DIR}/src/common/font_data.c
  ${CMAKE_SOURCE_DIR}/shared/contract/c/uc_json.c)
if(M5_CLANG)
  add_custom_command(
    OUTPUT ${M5_WEB_DIR}/studio.wasm
    COMMAND ${CMAKE_COMMAND} -E make_directory ${M5_WEB_DIR}
    COMMAND ${M5_CLANG} --target=wasm32 -O2 -std=c99 -ffreestanding -nostdlib -DUJ_FREESTANDING
            -Wall -Wextra -Werror
            -I${M5_DIR}/src/dashboard -I${M5_DIR}/src/common -I${CMAKE_SOURCE_DIR}/shared/contract/c
            -Wl,--no-entry -Wl,--strip-all -o ${M5_WEB_DIR}/studio.wasm ${M5_WASM_SRC}
    DEPENDS ${M5_WASM_SRC} ${M5_DIR}/src/dashboard/dash.h ${M5_DIR}/src/dashboard/dash_internal.h
            ${M5_STUDIO}/studio.h ${M5_DIR}/src/common/raster.h
    COMMENT "Building studio (C -> WebAssembly)")
  add_custom_target(studio_wasm ALL DEPENDS ${M5_WEB_DIR}/studio.wasm)
else()
  message(WARNING "clang not found: the browser dashboard (WebAssembly) is not built. Install LLVM/clang.")
endif()

# The optional 3D view consumes M4's own browser artifact.
set(M5_M4_DIR ${CMAKE_SOURCE_DIR}/modules/m4-motion-model-twin)
set(M5_M4_BUILD ${CMAKE_BINARY_DIR}/m4_twin)
add_custom_target(twin
  COMMAND ${CMAKE_COMMAND} -S ${M5_M4_DIR} -B ${M5_M4_BUILD} -G ${CMAKE_GENERATOR}
          -DCMAKE_BUILD_TYPE=Release -DCMAKE_DISABLE_FIND_PACKAGE_X11=ON
  COMMAND ${CMAKE_COMMAND} --build ${M5_M4_BUILD} --config Release --target m4_twin_web
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${M5_M4_BUILD}/web/twin ${M5_WEB_DIR}/twin
  COMMENT "Building the browser twin for Studio"
  VERBATIM)

if(M5_CLANG)
  add_dependencies(dev_stack studio_wasm)
  add_dependencies(gateway studio_wasm)
  add_custom_target(studio)
  add_dependencies(studio dev_stack twin)
endif()

# ---- tests (CTest); every measured requirement goes to ${M5_RESULTS} for the report
add_executable(test_gateway tests/test_gateway.c)
target_include_directories(test_gateway PRIVATE src/common)
target_link_libraries(test_gateway PRIVATE m5_gateway m5_mock)
add_executable(test_game tests/native/test_game.c)
target_include_directories(test_game PRIVATE src/common)
target_link_libraries(test_game PRIVATE game_core ultrasonik_contract)
add_executable(test_game_board tests/test_game_board.c)
target_include_directories(test_game_board PRIVATE src/common)
target_link_libraries(test_game_board PRIVATE game_core ultrasonik_contract)
if(NOT MSVC)
  target_link_libraries(test_game_board PRIVATE m)
endif()
add_executable(test_dashboard tests/test_dashboard.c)
target_include_directories(test_dashboard PRIVATE src/common)
target_link_libraries(test_dashboard PRIVATE dash_native m5_gateway m5_mock)
target_compile_definitions(test_dashboard PRIVATE GW_MODULE_DIR="${M5_DIR}")
add_executable(m5_report tests/m5_report.c)
target_link_libraries(m5_report PRIVATE m5_common ultrasonik_contract)

# order: clean the results, then every test, then the report (DEPENDS orders without skipping)
add_test(NAME m5_clean COMMAND ${CMAKE_COMMAND} -E rm -rf ${M5_RESULTS} ${M5_TMP})
set(M5_TESTS m5_game_native m5_game_board m5_gateway m5_dashboard m5_trace_fixture m5_validate_fixture
    m5_board_script)
add_test(NAME m5_game_native COMMAND test_game)
add_test(NAME m5_game_board COMMAND test_game_board)
add_test(NAME m5_gateway COMMAND test_gateway)
add_test(NAME m5_dashboard COMMAND test_dashboard --wasm ${M5_WEB_DIR}/studio.wasm)
if(M5_CLANG)
  find_program(M5_NODE NAMES node nodejs)
  if(M5_NODE)
    add_test(NAME m5_studio_wasm COMMAND ${M5_NODE} ${M5_DIR}/tests/test_studio.cjs ${M5_WEB_DIR})
    list(APPEND M5_TESTS m5_studio_wasm)
  endif()
endif()
add_test(NAME m5_trace_fixture COMMAND trace ${M5_DIR}/fixtures/session_demo.jsonl --param target_mm --out ${M5_TMP}/trace)
add_test(NAME m5_validate_fixture COMMAND uc_validate ${M5_DIR}/fixtures/session_demo.jsonl)
add_test(NAME m5_board_script COMMAND board_script --virtual --auto)
add_test(NAME m5_report COMMAND m5_report ${M5_RESULTS} ${M5_DIR}/reports/generated)
foreach(t ${M5_TESTS} m5_report)
  set_tests_properties(${t} PROPERTIES ENVIRONMENT "M5_RESULTS=${M5_RESULTS};M5_TMP=${M5_TMP}" DEPENDS m5_clean)
endforeach()
set_tests_properties(m5_report PROPERTIES DEPENDS "m5_clean;contract_c;contract_cpp;contract_c99;${M5_TESTS}")
set_tests_properties(${M5_TESTS} m5_report PROPERTIES RUN_SERIAL TRUE)
