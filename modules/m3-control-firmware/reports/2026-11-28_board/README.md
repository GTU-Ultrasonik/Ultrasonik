# M3 on the real control board — HIL run 2026-11-28

Firmware: `esp32` build of commit `1f040fb`, flashed to the control board. Produced with
`python standins/hil/run_board_hil.py --r33 600 --net-load 100` from `modules/m3-control-firmware/`.
Full results: `results.json`; plots: `plots/` (one per scenario, the R3.3 run is 10 min and not plotted).

**Setup.** ESP32 DevKit (ESP32-D0WD-V3, CH340C USB) on the computer's USB (height link);
CP2102 USB–UART adapter on GPIO16/17 (M1 link). The HIL simulator on the computer (Windows 11,
Python 3.13) plays M1, M2 (with the M2 filter stand-in), M4 and the M5 operator; commands, acks,
targets and status go over Wi-Fi (phone hotspot, 2.4 GHz). Before every scenario the board is
restarted through its EN pin, so each run starts from power-up (Fault), and is started with JSON
Reset and Start commands. Fault times are measured on the M1 serial line: the moment the board's
fan_cmd loses its enable flag.

Level: **S (board + HIL)**. No blower, camera or rig; B and R tests are not part of this run.

| Req | Scenario | Measured | Limit | Result |
|---|---|---|---|---|
| R3.3 | 10 min, targets 30 Hz + 100 extra datagrams/s (~900 B) + status 30 Hz | worst height → fan_cmd **2.08 ms**; 0 above 5 ms; 0 heights lost; 35 997 heights used | ≤ 5 ms, none missed | PASS |
| R3.4 | same run | 72 072 fan_cmd in 600 s (≈ 120 /s), CRC errors 0 | ≥ 100 /s | PASS |
| R3.9 | hold, 5 mm noise, 5 % dropped frames | mean 2.43 mm, swing 17.2 mm | ≤ 30, ≤ 50 mm | PASS |
| R3.8 | 30 → 50 cm step | overshoot 40.6 mm, settled 3.44 s, then mean 2.15 / swing 14.3 mm | < 50 mm, ≤ 4 s, ≤ 20 / ≤ 30 mm | PASS |
| R3.7 | M4 wave, 50 ms random delay + real Wi-Fi (p99 30 ms, max 78 ms) | board target vs sent: max 4.12 mm | ≤ 5 mm | PASS |
| R3.10 | live changes while flying | kp → ok; abs_max_rpm → read_only; kp 999 → out_of_range; mode → wrong_state | refused with reason | PASS |
| R3.5 | camera stops | blower commanded off after 191.8 ms | ≤ 200 ms | PASS |
| R3.6 | bridged heights only | blower commanded off after 191.0 ms | ≤ 200 ms | PASS |
| R3.11 | M1 fault / E-stop / fan_state lost | 8.5 / 10.0 / 100.1 ms | ≤ 100 / ≤ 100 / 100 ms + one frame | PASS |
| R3.2 | every failure: Fault kept until Reset, then Reset → armed → Start → flying | yes, in all five | as in the table | PASS |

No board restart, no CRC error and no malformed JSON in any scenario.

**Read with care.**
- R3.3's latency is measured by the board itself (`status.diag.lat_max_us`: receive of a height frame
  on the USB serial → fan_cmd written to Serial2). It does not include the USB/serial transfer from the computer.
- During the R3.3 run the extra load raised the Wi-Fi delay to 116 ms at most; with the 50 ms added delay
  this exceeds T3.7's 150 ms, and the target error in that run reached 28.5 mm. T3.7 is judged by its own run above.
- Wi-Fi delays are the variation above the fastest status (`net_delay_ms`), not absolute one-way delays.

**Found and fixed on the way** (commit `1f040fb`): false `fan_state_lost` from out-of-order receive
times of the two rx tasks; brownout resets while Wi-Fi transmitted (TX power now 11 dBm).
