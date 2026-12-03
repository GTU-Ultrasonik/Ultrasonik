/*
 * Control-board configuration (Section 2.3: every program reads its ports from a
 * configuration file). Override any value with a build flag (-D ...) or in
 * src/firmware/wifi_secrets.h, which is not in git:
 *
 *   #define M3_WIFI_SSID "rig-hotspot"
 *   #define M3_WIFI_PASS "..."
 *   #define M3_GATEWAY_IP "192.168.137.1"
 */
#pragma once

#if __has_include("wifi_secrets.h")
#include "wifi_secrets.h"
#endif

#ifndef M3_WIFI_SSID
#define M3_WIFI_SSID "ultrasonik"
#endif
#ifndef M3_WIFI_PASS
#define M3_WIFI_PASS ""
#endif

/* Wi-Fi transmit power in 0.25 dBm steps (WiFi.setTxPower). The full 19.5 dBm draws current
 * peaks that browned out a board on a weak USB port in the first HIL run; the board sits
 * next to the computer or the router, so 11 dBm is plenty. */
#ifndef M3_WIFI_TX_POWER
#define M3_WIFI_TX_POWER WIFI_POWER_11dBm
#endif

#ifndef M3_WIFI_RETRY_MS
#define M3_WIFI_RETRY_MS 15000 /* not connected this long: WiFi.begin again */
#endif

#ifndef M3_UDP_PORT
#define M3_UDP_PORT 5005 /* control board: command, target_points in */
#endif

/* status goes to the gateway (M5) and to M4's trajectory (5006) and model (5007)
 * programs (contract 1.0.0, section 3). Broadcast by default, so the board needs no
 * address; on the rig hotspot the gateway computer is 192.168.137.1. */
#ifndef M3_GATEWAY_IP
#define M3_GATEWAY_IP "255.255.255.255"
#endif
#ifndef M3_GATEWAY_PORT
#define M3_GATEWAY_PORT 5010
#endif
#ifndef M3_M4_IP
#define M3_M4_IP "255.255.255.255"
#endif
#ifndef M3_M4_PORT
#define M3_M4_PORT 5006
#endif
#ifndef M3_M4_MODEL_PORT
#define M3_M4_MODEL_PORT 5007
#endif

#ifndef M3_STATUS_PERIOD_MS
#define M3_STATUS_PERIOD_MS 33 /* 30 Hz */
#endif
