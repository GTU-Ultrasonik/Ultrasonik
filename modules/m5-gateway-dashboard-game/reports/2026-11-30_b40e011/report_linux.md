# M5 test report — Linux — 2026-11-30_09-13-31

- Commit: `b40e011` on `feat/m5-contract-gateway`
- System: Linux-6.18.44-fc-v880-x86_64-with-glibc2.39; Python 3.13.18
- Durations: quick (R5.3 30 s, R5.9a 60 s; --long for 10 min)
- All results are **simulated / stand-alone (S level)**: mock modules, recorded sessions and the virtual game board. No rig, no real module.

## Parts

| Part | Result | Detail |
|---|---|---|
| contract (Python + C++ + C99) | PASS | python: 79 passed in 0.07s; cpp: contract C++: 76 checks, 0 failures; c99: contract C99: ok |
| game native tests | PASS | game native: 220 checks, 0 failures |
| python tests (gateway, replay, trace, game board) | PASS | 14 passed in 78.22s (0:01:18) |
| dashboard build and browser tests | PASS | 7 passed (1.1m) |
| trace on the recorded session | PASS | trace table and plot in trace/ |

## Requirements

| ID | Requirement | Test | Limit | Measured | Result |
|---|---|---|---|---|---|
| R5.1 | C++ and Python encode and decode every message identically | shared/contract/tests/run_tests.py | all vectors equal in both languages; CRC 0x29B1; 1000 corrupted rejected; old/repeated ignored; new session accepted | python: 79 passed in 0.07s; cpp: contract C++: 76 checks, 0 failures; c99: contract C99: ok | PASS |
| R5.2 | Bad datagrams never break the gateway | test_R5_2_ten_thousand_malformed_datagrams_dropped_and_counted | 10 000 malformed: all dropped and counted; still running | dropped 10000 (reasons: {'not json': 4000, 'not_an_object': 1000, 'session': 1000, 'size': 1000, 'src': 1000, 'state': 1000, 'type': 1000}) | PASS |
|  |  | test_R5_2_malformed_over_real_udp_keeps_gateway_running | UDP: 10 000 malformed dropped, live data continues | dropped 10000, live True | PASS |
| R5.3 | Browsers get live data fast | test_R5_3_browser_delay_two_browsers | p95 delay < 100 ms; no growing delay | p95 33.9 ms, growth -0.1 ms (30 s, 2 browsers, 7200 samples; delay = gateway receive -> browser receive; quick run (set M5_LONG=1 for 10 min)) | PASS |
| R5.4 | Commands reach the right module and are confirmed or shown unconfirmed | test_R5_4_commands_reach_owner_and_are_confirmed | every command to its owner, ack + marker | 8/8 confirmed, 8 markers (reset:confirmed; start:confirmed; set:confirmed; set:confirmed; set:confirmed; recalibrate:confirmed; mode:confirmed; stop:confirmed) | PASS |
|  |  | test_R5_4_ignored_command_unconfirmed_after_500ms | unconfirmed after 500 ± 50 ms | 501–506 ms (10 commands to a silent mock M4) | PASS |
| R5.5 | Only one browser controls at a time; a silent module is shown offline | test_R5_5_one_controller_and_offline_module | one controller; offline shown within 4 s | control ok True, offline after 3192 ms | PASS |
|  |  | one controller in the dashboard | one controller | second browser sees who controls; controls disabled; hand-over works | PASS |
| R5.6 | Logging and replay reproduce a session and never reach the rig | test_R5_6_log_replay_log_again_and_no_commands | same messages and order; median timing error < 10 ms; no command sent in replay | 1207 msgs same=True, median err 0.25 ms, sent 0 (8 s session; both logs pass the contract validator: True) | PASS |
| R5.7 | A gateway restart is harmless | test_R5_7_gateway_restart_is_harmless | modules see no error; new session file; browsers live within 3 s | mocks running True, new log True, live after 0.05 s | PASS |
|  |  | browser live again within 3 s | < 3 s | 0.81 s after the gateway was back | PASS |
| R5.8 | Every live parameter can be changed and its state is shown | every parameter: pending → confirmed | pending, confirmed, refused shown | 18/18 confirmed; pending shown for 18 | PASS |
|  |  | refused shown | refused shown, value returned | badge "refused: infeasible", slider back to 100 | PASS |
|  |  | unconfirmed shown | unconfirmed after ~500 ms, value returned | after 587 ms, slider 0.2 | PASS |
|  |  | start/stop/reset enabled only when allowed | per state | fault → reset → idle → start → run → stop checked | PASS |
| R5.9 | Graphs mark every change and export the data; the trace finds its events | test_R5_9b_trace_finds_five_events_in_order | trace: five events found in the right order | {'command': 0.0, 'ack': 1.4, 'target_change': 22.5, 'speed_change': 22.5, 'ball_at_target': 1470.3} (session with mock modules and a known change target_mm 500 -> 300) | PASS |
|  |  | replay in the dashboard | labelled line at the right time (±1 sample); CSV and PNG saved; memory stable | 18 markers, worst 16.0 ms; CSV 912 lines; PNG ok; heap 2.7 → 2.6 MB (60 s replay (quick run; M5_LONG=1 for 10 min); markers: target_mm → 300 | mode sine | freq_hz → 0.4 | amp_up_mm → 100 | stop) | PASS |
|  |  | src/gateway/trace.py on fixtures/session_demo.jsonl | five events found in order | complete in order (recorded session with a known change target_mm 500 → 300; see trace/ table and plot) | PASS |
| R5.10 | Every button press is counted exactly once | tests/native/test_game.c | 200 presses quick and slow -> each counted once | 200 of 200 counted (6 ms bounce on every edge) (native, game core) | PASS |
|  |  | test_R5_10_press_script_200_presses | 200 presses quick and slow → each counted once (frames) | 200 target changes (press script on the virtual board, 6 ms bounce at both edges) | PASS |
| R5.11 | A hit is detected only at the ball's level and reported at once | tests/native/test_game.c | hit only at the ball's level; game_out hit within 50 ms | 8/8 hits at the level, 0/56 away, 56/56 scored; game_out with hit 0 ms after the step (native, game core) | PASS |
|  |  | test_full_game_against_control_board_script | one full game against the control-board script | score 27, hit at 27.9 s (waiting → countdown → playing → over; the fake M3 drops the ball after the hit) | PASS |
|  |  | test_R5_11_hit_reported_within_50ms_at_frame_level | game_out hit within 50 ms (frames, virtual board) | 0 ms (time from the obstacle reaching column 1 at the ball's level to game_out with hit) | PASS |
| R5.12 | The game pauses when the ball height stops and resumes after | tests/native/test_game.c | paused within 200 ms; resumes when data returns | paused 200 ms after the last game_in; resumed at once (native, game core) | PASS |
|  |  | test_R5_12_pause_without_game_in_and_resume | paused within 200 ms after game_in stops; resumes | paused after 200 ms, resumed True (measured from the last new game_in; repeats of it (old sequence number) every 33 ms were ignored) | PASS |
| R5.13 | M5 runs alone on Windows and Linux | tests/run_all.py | one command runs everything and writes the report | all parts passed (Linux 6.18.44-fc-v880; the other system in CI) | PASS |

## Not covered here

- B / R evidence: the game board with its LED display and buttons (needs the parts), and IT-07 on the real rig (R5.9 on the rig, issue #38).
