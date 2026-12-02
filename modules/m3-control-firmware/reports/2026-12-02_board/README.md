# M3 on the real control board — HIL run 2026-12-02

Firmware: `esp32` build of `main` at `fbbca48` (PR #48) plus this branch's decoder fix
(`fix/m3-contract-resync`) and the game scenario of `feat/m3-game-hil`, merged locally
for the run. Produced with `python standins/hil/run_board_hil.py --r33 600 --net-load 100`
from `modules/m3-control-firmware/`. Full results: `results.json`; plots: `plots/` (one per scenario; the 10 min R3.3 run is not plotted).

**Setup.** ESP32 DevKit (CH340 USB) on the computer's USB (height link); one CP2102
USB–UART adapter on GPIO16/17 (M1 link) and a second on GPIO26/27 (game-board link).
The HIL simulator on the computer (Windows 11, Python 3.13) plays M1, M2 (with the M2
filter stand-in), M4, the M5 operator and the game board; commands, acks, targets and
status go over Wi-Fi (phone hotspot, 2.4 GHz). Before every scenario the board is
restarted through its EN pin and started with JSON Reset and Start commands. Fault
times are measured on the M1 serial line (fan_cmd loses its enable flag).

Level: **S (board + HIL)**. No blower, camera or rig; B and R tests are not part of this run.

| Req | Scenario | Measured | Limit | Result |
|---|---|---|---|---|
| R3.3 | 10 min, targets 30 Hz + 100 extra datagrams/s (~900 B) + status 30 Hz | worst height → fan_cmd **2.18 ms**; 0 above 5 ms; 0 heights lost; 35 997 heights used | ≤ 5 ms, none missed | PASS |
| R3.4 | same run | 72 073 fan_cmd in 600 s (≈ 120 /s), CRC errors 0, sequence errors 0 | ≥ 100 /s | PASS |
| R3.9 | hold, 5 mm noise, 5 % dropped frames | mean 2.57 mm, swing 14.4 mm | ≤ 30, ≤ 50 mm | PASS |
| R3.8 | 30 → 50 cm step | overshoot 40.9 mm, settled 3.42 s, then mean 2.00 / swing 14.4 mm | < 50 mm, ≤ 4 s, ≤ 20 / ≤ 30 mm | PASS |
| R3.7 | M4 wave, 50 ms random delay + real Wi-Fi | board target vs sent: max 4.43 mm | ≤ 5 mm | PASS |
| R3.10 | live changes while flying | kp → ok; abs_max_rpm → read_only; kp 999 → out_of_range; mode → wrong_state | refused with reason | PASS |
| R3.5 | camera stops | blower commanded off after 191.7 ms | ≤ 200 ms | PASS |
| R3.6 | bridged heights only | blower commanded off after 194.2 ms | ≤ 200 ms | PASS |
| R3.11 | M1 fault / E-stop / fan_state lost | 7.3 / 7.4 / 96.5 ms | ≤ 100 ms | PASS |
| R3.2 | every failure: Fault kept until Reset, disabled output zero, then Reset → armed → Start | yes, in all five | as in the table | PASS |
| R3.10, 6.6 | game: a script plays the game board on GPIO26/27 | game_in 30.0 Hz (max gap 40.9 ms, no sequence gap); game_out in hold mode ignored (target moved 0 mm); levels 4/6/3 → target error ≤ 0.04 mm; game board silent 3 s → last target held; hit → blower off after 17.8 ms, then Idle | see `hil_sim.game_checks` | PASS |

No board restart, no CRC error and no malformed JSON in any scenario.

**Read with care.**
- R3.3's latency is measured by the board itself (`status.diag.lat_max_us`: receive of a height frame
  on the USB serial → fan_cmd written to Serial2). It does not include the USB/serial transfer.
- fan_cmd intervals seen by the computer: mean 8.3 ms, max 15.8 ms, 352 of 72 074 above 12 ms. These
  include the CP2102 adapter's USB buffering; M1's link timeout is 98 ms.
- During R3.3, 981 of 17 464 target_points were refused (late under the extra Wi-Fi load); R3.7 is
  judged by its own run above. Wi-Fi delays are the variation above the fastest status, not one-way delays.
- fan_state lost at 96.5 ms is close to its 100 ms limit by design: the timeout itself is 100 ms.
- Game, level 6 → 3 (743 → 421 mm): the ball undershoots to about 360 mm before settling (see
  `plots/game_board.png`); the hold window afterwards has a mean error of 8 mm.

**Compared with 2026-11-28** (`../2026-11-28_board/`, older firmware): same results within a few mm or
ms; R3.3 2.08 → 2.18 ms with the resynchronising decoder; game link tested for the first time.
