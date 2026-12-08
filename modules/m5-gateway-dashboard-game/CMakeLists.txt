# M5: gateway, stand-ins, tools, dashboard (WebAssembly) and the game board's native parts.
set(M5_DIR ${CMAKE_CURRENT_SOURCE_DIR})
set(M5_WEB_DIR ${CMAKE_BINARY_DIR}/web)

add_library(m5_common STATIC src/common/ev.c src/common/wsproto.c src/common/serial.c src/common/wsclient.c
  src/common/raster.c src/common/font_data.c)
target_include_directories(m5_common PUBLIC src/common)
if(WIN32)
  target_link_libraries(m5_common PUBLIC ws2_32 winmm)
endif()

add_library(m5_gateway STATIC src/gateway/gw_core.c src/gateway/gw_log.c src/gateway/gw_server.c)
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
