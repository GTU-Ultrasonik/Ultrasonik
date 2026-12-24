# Ultrasonik message contract — version 1.2.0

**Status: proposed for freeze.** M5 owns this document. The byte layouts are the
ones M3 has run since its first HIL tests and on the real ESP32 board, made
official here, so M3 needs no change. Every other module builds against this version.
A change after the freeze needs M5 and every affected team to agree, a new
version number, and regenerated test vectors.

Source of truth for code: [`schemas/contract.json`](schemas/contract.json). This page explains it.

| Part | File |
|---|---|
| Machine-readable contract | `schemas/contract.json` |
| C tables generated from it at build time | `c/tools/uc_gen.c` → `uc_tables.h`, `uc_tables.c` |
| Serial frames (header only, C99 and C++11) | `cpp/ultrasonik_contract.h` |
| JSON messages, file formats, validator (C) | `c/uc_json.*`, `c/uc_msg.*`, `c/uc_files.*`, `c/tools/uc_validate.c` |
| Test vectors (known bytes) | `test_vectors/vectors.json`, `test_vectors/json_vectors.json` (`c/tools/uc_make_vectors.c`) |
| Tests (T5.1) | `tests/test_contract.c`, `tests/test_contract_cpp.cpp`, `tests/test_contract_c.c` |

## 1. Units and reference

Height in mm, as the ball centre above the top of the bottom grille. Velocity in mm/s.
Speed in rpm. Power in per mille (0–1000). Time in ms; camera capture times in µs.
JSON may carry decimals (frequency in Hz, gains). The interface shows cm, % and s.
Every device measures timeouts with its own monotonic clock from the moment a
message arrives; times from different devices are never compared directly.

## 2. Serial frames (real time, wired)

115200 baud, 8N1. All multi-byte fields little-endian.

```
A5 5A | type u8 | len u8 | session u32 | seq u32 | payload (len bytes) | crc u16
```

* CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF, no reflection, xorout 0x0000, over
  type..payload (not the start bytes, not the CRC). `crc("123456789") = 0x29B1`.
* Receiver: search A5 5A, wait for the whole frame, check the CRC. A wrong CRC drops
  the frame, counts it, and restarts the search one byte after that frame's start,
  so a corrupted length byte cannot hide the frames that follow.
* **Session / sequence.** A sender picks a random session id at start (hardware RNG
  or the OS) and numbers its frames from 0, one higher for every frame, even when
  the content repeats. A receiver keeps one tracker per sender:
  same session and `seq <= last` → **old**, ignored, and never refreshes a timeout;
  a different session → **new session**: forget the old one, accept from this number.
  A new session never starts the blowers by itself.

### Payloads

| Type | Message | From → to | Len | Payload (little-endian) |
|---|---|---|---|---|
| 0x01 | `height` | M2 → M3 | 21 | `raw_mm i16, filt_mm i16, vel_mm_s i16, flags u8, frame_no u32, capture_us u64, fps_x10 u16` |
| 0x10 | `fan_cmd` | M3 → M1 | 4 | `bottom_rpm u16, top_level u8 (0–3), flags u8` |
| 0x11 | `fan_config` | M3 → M1 | 8 | `kp_x1000 u16, ki_x1000 u16, rate_rpm_s u16, power_limit_pm u16` |
| 0x12 | `fan_state` | M1 → M3 | 12 | `bottom_rpm u16, bottom_power_pm u16, top_power_pm u16, state u8, fault_code u8, echo_seq u32` |
| 0x20 | `game_in` | M3 → game | 8 | `ball_mm i16 (-32768 = invalid), range_lo_mm i16, range_hi_mm i16, game_enabled u8, obstacle_speed u8 (unused since 1.1.0)` |
| 0x21 | `game_out` | game → M3 | 7 | `zone u8 (0–5, 0 = lowest), in_zone u8, phase u8, score u16, knob_pm u16 (0–1000)` |
| 0x7F | `sim_ctrl` | M1 test tools → M1 simulated-blower builds | 1 | `flags u8`: bit0 E-stop, bit1 speed wire cut, bit2 stall, bit3 freeze. **M1-local** (1.2.0): never sent by M3, never on the rig link; the type is reserved for it |

Flags: `height.flags` bit0 raw valid, bit1 filtered valid, bit2 bridged.
`fan_cmd.flags` bit0 enable, bit1 re-arm, bit2 BENCH (**M1-local**, 1.2.0: only M1's characterization
tool sets it; `bottom_rpm` then carries power in per mille; M3 never sets it). Other bits stay 0.

Enums:

| Name | Values (index = wire value) |
|---|---|
| `fan_state.state` | 0 off, 1 armed, 2 run, 3 fault, 4 estop |
| `fan_state.fault_code` | 0 none, 1 link_lost, 2 no_speed_at_start, 3 speed_signal_lost, 4 estop, 5 power_up, 6 internal, 7 new_session (1.2.0: M3 restarted while M1 was armed or running) |
| `game_out.phase` | 0 waiting, 1 countdown, 2 playing, 3 paused, 4 over |

## 3. Network messages (JSON over UDP)

One JSON object per datagram, at most 1400 bytes, ASCII, no NaN/Infinity.
Every message has these fields:

| Field | Type | Meaning |
|---|---|---|
| `type` | string | message name |
| `src` | `m1`…`m5` | sender |
| `session` | u32 | sender's random session id (changes when it restarts) |
| `t` | integer ms | sender's monotonic clock |

Receivers ignore unknown extra fields, so a sender may add diagnostics.

| Message | From → to | Rate | Fields (✱ required) |
|---|---|---|---|
| `height` | M2 → M5, M1 tool | every frame | `raw_mm` (null if invalid), `raw_valid`✱, `filt_mm`, `vel_mm_s`, `filt_valid`✱, `bridged`✱, `frame`✱, `capture_us`✱, `fps`✱ |
| `status` | M3 → M5, M4 | 30 Hz | `state`✱ (idle, launch, run, fault), `fault`✱ (none, power_up, no_height, fan_state_lost, m1_fault, estop, launch_failed), `mode`✱ (hold, wave, game), `target_valid`, `target_mm`, `h_used_mm`, `n_wanted_rpm`, `rpm`✱, `bottom_power_pm`✱, `top_power_pm`✱, `top_level`, `m1_state`, `m1_fault_code` (0–7, M1's fan_state.fault_code), `game_phase`, `game_score`, `game_zone` (0–5) and `game_in_zone` (game mode only, from game_out), `ball_stuck`, `diag` |
| `target_points` | M4 → M3 (and M5) | 30 Hz | `points`✱: 1–16 × `{t✱ (ms, M4 clock), h✱ (mm), ff (extra rpm above hover), top (0–3)}`, up to 200 ms ahead |
| `model_height` | M4 → M5 | 30 Hz | `h_mm` (null if none), `valid`✱, `reset` (true on the sample where it was reset to the measured height) |
| `command` | M5 → M2, M3, M4 | on change | `request_id`✱ (u32), `cmd`✱ (`start`, `stop`, `reset`, `mode`, `set`, `recalibrate`), `mode` (for `mode`), `param` and `value` (for `set`) |
| `ack` | M2, M3, M4 → M5 | one per command | `request_id`✱, `cmd`✱, `ok`✱, `pending` (Reset accepted, waiting for M1 armed), `param`, `applied` (value in force now), `reason`✱ |
| `marker` | M5 → browsers | each accepted change | `request_id`✱, `label`✱, `param`, `value`, `module`✱ |
| `health` | M5 → browsers | 1 Hz | `modules`✱: `{m2: {online, age_ms, msgs, bad}, …}` |

Ack reasons: `ok`, `pending_m1_armed`, `unknown_param`, `read_only`, `out_of_range`,
`not_a_number`, `conflict`, `wrong_state`, `wrong_mode`, `unknown_command`,
`no_height`, `m1_not_armed`, `m1_fault`, `estop`, `no_target`, `no_fan_state`,
`not_game_mode`, `infeasible` (M4: the ball cannot follow these settings).
Gateway only (never sent by a module): `module_address_unknown`, `no_ack`.

**Command handling.** The receiver range-checks every command and answers it with
exactly one `ack`. A command with the same `session` and `request_id` as the last
one is answered again, not applied twice. A command with no ack within 500 ms is
shown as unconfirmed.

### Ports

| Port | Listener |
|---|---|
| 5003 | M2 commands |
| 5005 | M3 control board (command, target_points) |
| 5006 | M4 trajectory program (command, status) |
| 5007 | M4 model program (status) |
| 5010 | M5 gateway (height, status, model_height, ack, target_points) |
| 8080 | M5 HTTP and WebSocket |

Every program reads its ports, host addresses, serial port names and camera index
from a configuration file (`config/system.example.json`).

### Addresses on the rig network

The rig network is the Wi-Fi hotspot of the demo laptop, which runs Ubuntu (1.2.0; until 1.1.0
this section assumed Windows Mobile Hotspot at 192.168.137.1). Ubuntu's shared-connection hotspot
gives the laptop **10.42.0.1** [to confirm on the demo laptop: `ip -4 addr` while the hotspot is on];
the boards get their addresses by DHCP. M2, M4 and the gateway run on the laptop itself, so for
them the gateway is simply 127.0.0.1. No program hard-codes the hotspot address.

| Sender | Sends to |
|---|---|
| M2 (`height`), M4 (`target_points`, `model_height`, `ack`) | gateway **127.0.0.1:5010** (all on the laptop) |
| M3 (`status`, `ack`) | gateway at the laptop's hotspot address **10.42.0.1:5010**, or the broadcast address 255.255.255.255:5010 (M3's default, works with any hotspot) |
| M3 (`status`) | also M4 trajectory 5006 and M4 model 5007, at the computer's address |
| M4 (`target_points`) | control board, its address : 5005 |
| Gateway (`command`) | the address each module's own messages come from, at its command port |

The gateway learns each module's address from the messages it receives (configuration
host `auto`), so no board needs a fixed address; a fixed host in `gateway.json` overrides
it. A command to a module the gateway has not heard from yet is refused
(`module_address_unknown`). Sending to 255.255.255.255 also reaches the gateway on the
hotspot.

## 4. Live parameters

The dashboard can only offer what is in this table; it takes the names and ranges
from `schemas/contract.json`, so an out-of-range value cannot be entered. The owner
module checks the range again and answers with an `ack`.

| Name | Owner | Range | Unit |
|---|---|---|---|
| `kp`, `ki`, `kd` | M3 | 0–200, 0–200, 0–50 | rpm per mm (… s) |
| `hover_rpm` | M3 | 500–6000 | rpm |
| `target_mm` | M3 | 40–900 | mm |
| `rate_rpm_s` | M3 | 100–20000 | rpm/s |
| `n_min_rpm`, `n_max_rpm` | M3 | 800–3000, 1000–6000 | rpm |
| `obstacle_speed` | M3 | 1–10 | — |
| `centre_mm` | M4 | 100–900 | mm |
| `amp_up_mm`, `amp_down_mm` | M4 | 0–400 | mm |
| `freq_hz` | M4 | 0.05–2.0 | Hz |
| `rise_fall_ratio` | M4 | 0.2–1.0 | rise time / fall time |
| `top_assist` | M4 | 0–1 | — |
| `ff_enable` | M4 | 0–1 | — |
| `threshold` | M2 | 30–250 (1.2.0: M2's own range) | grey level |
| `filter_strength` | M2 | 0–1 | — |

Each parameter in `schemas/contract.json` also carries `help` (`what`, `up`, `down`):
what it is and what raising or lowering it does. The dashboard shows it in an info box.

Read-only safety values (visible, never writable by any message):
`height_timeout_ms` 200, `fan_state_timeout_ms` 100, `abs_max_rpm` 6000,
`max_power_pm` 900, `launch_push_ms` 1500.

Commands: `start`, `stop`, `reset` → M3. `recalibrate` → M2. The dashboard
mode (`hold`, `sine`, `asym`, `game`) is sent as `mode` to M3 (`hold`, `wave`, `wave`,
`game`) and, except for `game`, to M4 (`hold`, `sine`, `asym`).

## 5. Gateway ↔ browser (WebSocket, port 8080, path `/ws`)

Every frame is one JSON object with a `ws` field. The gateway time `rx` (ms since
the gateway session started) is the one shared clock for graphs.

Gateway → browser:

| `ws` | Content |
|---|---|
| `hello` | `client`, `contract`, `replay` (bool), `controller` (client id or null), `params` (last confirmed values), `parameters` (the contract table) |
| `data` | `items`: `[{rx, msg}]`: rig messages, at most 30 per second, newest value per sender and type |
| `event` | `rx`, `msg`: every `ack`, `marker` and `health`; never dropped |
| `control` | `controller`: the client that holds control (null = nobody) |
| `cmd_state` | `client_req`, `state` (`pending`, `confirmed`, `refused`, `unconfirmed`), `reason`, `param`, `value`, `applied` |
| `error` | `reason` (e.g. `not_controller`, `replay_mode`, `bad_request`) |

Browser → gateway:

| `ws` | Content |
|---|---|
| `control` | `action`: `take` or `release`. Only one browser holds control; others watch. |
| `cmd` | `client_req`, `cmd`, and `param`/`value` or `mode`. Accepted only from the controller and never in replay mode. |

## 6. Files

**Session log** (gateway): JSON lines, `session_YYYY-MM-DD_HH-MM-SS.jsonl`.
Line 1: `{"log": "ultrasonik-session", "contract": "<version>", "started": "..."}`.
Then one line per message: `{"rx": ms, "dir": "in"|"out"|"note", "peer": "...", "msg": {...}}`
at full rate, plus every command and marker.

**Characterization dataset** (M1 tool → M4, M3): CSV with the header
`t_ms,test,run,cmd_rpm,top_level,direct_pwm_pm,rpm,bottom_power_pm,top_power_pm,m1_state,height_mm,height_valid`.
Empty `height_mm` means no height. One file per test plan; `t_ms` never goes back
within one `(test, run)`.

**Model parameter file** (M4 → M3 simulator):
`{"model": "ultrasonik-plant", "version": 1, "coefficients": {"name": number, ...}, "source": "..."}`.

Validate any of these, or a single JSON message, with:

```
build/shared/contract/uc_validate FILE [FILE ...]      (after cmake --workflow --preset default)
```

## 7. Timeouts and fixed safety values

| What | Value | Who |
|---|---|---|
| No new real height → M3 fault, blowers off | 200 ms | M3 |
| No new valid `fan_cmd` → M1 outputs off | 100 ms | M1 |
| No `fan_state` → M3 fault | 100 ms | M3 |
| Hardware watchdog cut-off | ≤ 250 ms | hardware |
| No `game_in` → game paused | 200 ms | game board |
| Command without ack → unconfirmed | 500 ms | M5 |
| No message → module offline | 3 s | M5 |

These values are not parameters and no message can change them.

## 8. The game link (1.1.0)

The team replaced the obstacle game of the project document (Section 8.3) with a **zone game**:
seven LED strips beside the tube mark six zones; the game board lights the two strips around a
target zone, and the player holds the ball there with a potentiometer that sets the bottom
blower directly. Three seconds in the zone scores a point and a new zone is chosen; a game lasts
60 s.

- **Game board (M5)** chooses the zone, lights the strips, reads the potentiometer, keeps time
  and score, and sends `game_out` at least every 33 ms and at once on every change.
- **Control board (M3)** sends `game_in` as before. In game mode and in the phase `playing` it
  sets the bottom blower from `knob_pm` instead of running the height controller:
  `fan_cmd.bottom_rpm = 0` for `knob_pm` 0, otherwise `800 + knob_pm × (n_max_rpm − 800) / 1000`
  (1.2.0: never 1–799 rpm, which M1 treats as off, CR-M1-03), through its usual limits and rate limit.
  In every other phase `knob_pm` is 0 and the ball rests on the grille. `zone`, `in_zone` and
  `score` are for the status message and the dashboard; M3 does not act on them.
- All safety paths are unchanged: no new real height for 200 ms still means fault and blowers
  off, and the absolute maximum power still applies.
- A receiver built for 1.0.0 rejects the 7-byte `game_out` (wrong length) instead of reading it
  wrongly.

## 9. Freeze checklist

- [x] Message type ids, field names, widths, signedness, units, ranges and payload layouts
- [x] CRC byte order (little-endian) and parser resynchronisation
- [x] JSON fields, request id and repeated-command handling, timestamps, sessions
- [x] Characterization CSV, model file and session log formats
- [x] C/C++ implementation, generated tables, validator
- [x] Golden vectors for every message, plus malformed, duplicate and restarted-session cases
- [x] T5.1 passes locally (Linux); Windows run in CI (`.github/workflows/m5-gateway-dashboard-game.yml`)
- [ ] Agreement of M1, M2, M3, M4 recorded (name and date) — then status becomes **frozen**
- [ ] M3 agrees to the 1.1.0 `game_out` and the knob-driven game mode (Section 8)
- [x] 1.2.0: M1's change requests CR-M1-01 (fault code 7) and CR-M1-02 (BENCH, SIM_CTRL as M1-local), and the Ubuntu rig network (CR-M2-02); M3's and M4's status fields m1_fault_code (CR-M3-01), game_zone and game_in_zone (CR-M4-01)
