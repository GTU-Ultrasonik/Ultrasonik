# M1 handoff notes — where things are, what they do, why

Written when the software part was handed over (2026-11-30, branch `feat/m1-blower-control`).
The README has the commands and the requirement table; this file has the reasoning and the open work.

## 1. State in one paragraph

The hardware-free core (states, link checks, limits, speed measurement, PI, faults, heartbeat, fan_state) is
done and tested natively against a simulated blower; all S requirements pass. The computer-side tools were rewritten
from Python to C++17 on 23 December 2026 (program `m1`) and give the same dataset on the virtual board. The
`esp32_simblower` firmware has run on a DevKit (3 December); the `esp32` build with a driver board and a real blower
has not, and no B or R test has been done. Pins are provisional.

## 2. Map

| You want to… | Look at |
|---|---|
| change a decision (state, limit, fault, timeout) | `src/core/m1_core/m1_ctrl.c` — `on_fan_cmd`, `update`, `m1_ctrl_tick` |
| change a fixed number | `src/core/m1_core/m1_limits.h` (the only place) |
| change the speed loop | `src/core/m1_core/m1_pi.c` (PI, anti-windup, feed-forward curve) |
| change how speed is measured | `src/core/m1_core/m1_speed.c` |
| change pins / PWM / ISR / task | `src/firmware/m1_pins.h`, `src/firmware/main.cpp` |
| change the simulated blower | `src/core/m1_core/m1_blower_sim.c` (also used inside `esp32_simblower`) |
| write a new native test | copy a folder in `tests/native/`, use `m1_bench` (`bench_rearm`, `bench_run_cmd`, `bench_step_ms`) and `bench_metric(...)` for the report |
| talk to a board from the computer | `tools/link.hpp`: `SerialBoard("COM7")` or `VirtualBoard()`, then `M3Player` |
| change the dataset | `tools/characterize.cpp` (the plans), `tools/dataset.cpp` (`SUMMARIES`, `validate()`, plots) |

Rule kept everywhere: `src/core` never calls hardware and never reads a clock; time is passed in (µs, wrapping
32-bit counter, compared with signed differences). That is why every rule can be tested in milliseconds.

## 3. Decisions and why

**Contract.** M1 has its own copy of the frame codec (`src/core/contract`), with the same provisional payloads as
M3, because modules must not compile each other's code. The native contract test checks M3's golden frames.
Two M1-only additions M3 never sends: `fan_cmd` flag `BENCH` (0x04: the speed field carries power in ‰ — the
tool's bench mode for the speed curve) and frame type `SIM_CTRL` (0x7F: E-stop / wire cut / stall / hang for the
simulated-blower firmware). Both must be raised at the contract freeze (#1).

**Link timeout 98 ms, not 100.** The check runs in a 1 ms loop; with 100 ms the outputs went off at 100–101 ms.
98 ms keeps R1.4 (≤ 100 ms) with margin. M3 sends every 10 ms, so 98 ms is still ~10 missed frames.

**Only `fan_cmd` refreshes the link timer**, not `fan_config` (the doc talks about valid *commands*). Repeated or
older sequence numbers are ignored and refresh nothing (R1.4b).

**New M3 session → off, even without a timeout.** The doc assumes a restart of M3 always first means a lost
link. If M3 restarted faster than 98 ms that would not hold, so a new session while armed/running latches off
(fault code 7). The first session after power-up is accepted normally.

**Re-arm and enable in the same frame does not start the blower.** The doc: after re-arm M1 "reports armed and
waits for an enabling command". M3's reset sequence sends re-arm with the blowers disabled anyway.

**Fault latching and clearing.** Fault / lost link / E-stop all latch off. Re-arm is accepted when M1's own cause
has cleared: for the E-stop that means released (pressed E-stop ignores re-arm; release goes to off, still not
armed); speed faults have no observable "cleared" state, so re-arm is accepted and the 500 ms / 300 ms checks
judge the next start again.

**"Switched on" means rpm_cmd ≥ 800 rpm** (or bench power > 0). Below that the blower is off and no speed fault
is checked. The 500 ms start-up timer starts at switching on.

**Speed measurement.** Mean of the last two pulse periods. Reported speed (`fan_state`) also uses the time since
the last pulse when that is longer than a period (slowing down), and 0 rpm after 200 ms without a pulse.

**The PI uses only measured periods, and holds when pulses are overdue.** Found from the demo timeline: with the
speed wire cut, the measured speed fell, the PI pushed power to 90 %, and the blower ran flat out for 300 ms until
the fault — that would shoot the ball up. Now: if the next pulse is more than 2 periods + 5 ms late, or fewer
than 3 pulses arrived since switching on, the output is the curve power plus the integral as it was (open
loop). Tested: no power rise on a cut wire (`test_R1_8b_cut_signal_does_not_push_power_up`). Side effect: the
start-up from standstill runs on the curve until 3 pulses (~100 ms).

**PI tuning (on the simulated blower, provisional).** kp = 0.3 ‰/rpm, ki = 4 ‰/(rpm·s), feed-forward from the
speed curve, integration only within ±300 rpm of the set-point. Without that band the integrator wound up during
big steps and overshot ~30 %; with it: 30 → 70 % settles in 210 ms with 2 % overshoot, and with a ±20 % wrong
model in ≤ 375 ms, ≤ 8 %. Step down (70 → 30 %) takes ~650 ms because a blower cannot brake (it coasts) — it is
recorded, not judged; T1.1 only names the upward step. **Retune on the real blower** (`fan_config` sets kp/ki).

**Real blower (23 December 2026).** Delta DATB0825B2S, bench, free outlet: 5760 rpm at full power, 4770 at the 90 %
limit, about 10 s from rest to full speed. It changes speed at only 350 to 700 rpm/s, so the gains tuned on the
simulated blower make it swing without end (in a model fitted to the measurement); kp 0.1 and ki 0.2 do not
(`tests/native/test_real_blower`). M3 and M4 must count on this slow response.
On the bench it held 2000, 3000 and 4000 rpm. While running it never gets less than 20 % power: at 4 % it stopped. A `fan_config` from M3, or `limit`,
`kp`, `ki` in `m1 manual`, replaces these gains.

**Feed-forward curve** is the simulated blower's curve inverted (`m1_curve_default`). Replace it with the measured
`speed_curve.csv` once the real blower is characterized (`m1_ctrl_set_curve`; today it is compiled in).

**Fixed limits** (`m1_limits.h`): 90 % power, 6000 rpm, power rise ≤ 4000 ‰/s. `fan_config` can only lower the
power limit and the ramp rate; gains are clamped. A lower limit and a stop act at once (no rate limit on falls).
A self-check in every tick latches fault 6 if an output ever breaks an invariant.

**Heartbeat** toggles every 5 ms only while a new valid `fan_cmd` arrived within the timeout and the self-check
passes; it is driven by the control loop itself, never by a timer/PWM peripheral, so a hung loop stops it.

**fan_state** every 10 ms; if the loop was late it resyncs instead of bursting.

**Simulated blower** (placeholder physics until characterization): no rotation below 10 % power, 6600 rpm at
100 %, curve exponent 0.8, τ 0.12 s up / 0.35 s coasting, 2 pulses per turn. `gain` simulates a wrong model.

**Firmware.** One FreeRTOS task on core 1 at 1 kHz does everything in a fixed order (link bytes → pulses →
E-stop → tick → outputs → fan_state). The tach ISR only stores pulse times in a 64-entry ring. E-stop input is
debounced with two equal reads. PWM 25 kHz, 10 bit. In `esp32_simblower` the M3 link is the USB serial so the
demo needs only a cable; on the real build the USB serial prints one status line per second.

**Dataset format.** The main output is `dataset.csv` in the contract 1.2.0 format (M5 owns the contract),
the file M4 fits from; test names are M4's (`speed_curve`, `speed_sweep`, `spin_up`, `speed_step`,
`top_levels`, and on the rig `hover`, `ball_step`, `top_assist`). Summary CSVs listed in `SUMMARIES` and
`meta.json` stay for the report. A speed the blower cannot reach is recorded with a reason, not treated as an
invalid dataset. The ball plan (`--plan ball --heights PORT --out <blower folder>`) is rig only; it holds the
ball with a slow PI loop on height and records a hover run from lift-off. `standins/sim_ball.hpp` is a
simulated ball (M4's model) so the ball plan can be tested without the rig; the hover speed it finds is within
1 % of the simulated one, and M4's fit on the result gives back the simulated hover speed and terminal velocity.
M4's C++ program reads this format (`m4 fit --dataset FILE`). Its fit fails with "the dataset does not determine the
coefficients" when the top blower hardly moves the ball (seen with a simulated effect of 180 rpm; 450 rpm works). On a
rig without a top blower use `--no-top`: without the `top_assist` runs the fit keeps its start values for that blower.

**Tools in C++.** One program, `m1`. The virtual board is the core and the simulated blower linked into the program, so
frames still pass through the real codec, without a second process. The serial link waits up to 3 s for the first
`fan_state` (opening the port can reset the board), keeps DTR/RTS off, and reports a board that is silent for 1 s. Every
start uses a new random session: M1 ignores old sequence numbers of a session it knows.

## 4. Open work, in order

1. **Flash `esp32_simblower` on a DevKit and run `m1 demo --port COMx`, `m1 manual` and
   `m1 characterize`.** The C++ tools have not talked to a real board yet; when they have, delete the Python tools.
2. **Confirm the wiring with the hardware team** and fix `m1_pins.h`: PWM polarity of the driver board, enable
   polarity, tach pull-up/filter and edge, E-stop contact type (`ESTOP_PRESSED_LEVEL`), heartbeat pin to the
   watchdog. Then `pio run -e esp32 -t upload`.
3. **Run CI** (open the PR) and store the Windows/Linux reports under `reports/<date>_ci/` like M2 did.
4. **B tests when parts arrive:**
   - R1.2: `m1 characterize --port COMx` on a real blower; compare holds with ±3 % (±5 % open loop).
   - R1.3: needs a pulse-generator board (a spare MCU producing known frequencies) — firmware not written.
   - R1.4(d), R1.5: oscilloscope/logic analyser on enable and the blower supply; for R1.5 a test build that
     freezes the control loop is needed on the real board (`SIM_CTRL` freeze exists only in the sim build).
   - R1.8(e): spin-up times at 30/60/100 % come out of the dataset (`spinup.csv`, `first_pulse_ms`).
5. **Use the measured speed curve** as feed-forward and retune kp/ki on the real blower.
6. **R1.12 on the rig** with M2 running: `--heights 5011`.
7. **Contract freeze (#1):** replace `src/core/contract` and M1's copy of the layouts with the frozen ones;
   get `BENCH` and `SIM_CTRL` accepted or moved.

## 5. Numbers to know

| | Value | Where |
|---|---|---|
| Link timeout | 98 ms | `M1_LINK_TIMEOUT_US` |
| No pulse → 0 rpm | 200 ms | `M1_ZERO_RPM_US` |
| Start-up check / signal loss | 500 ms / 300 ms | `M1_SPINUP_US`, `M1_SIGNAL_LOSS_US` |
| Max power / max speed | 90 % / 6000 rpm | `M1_POWER_MAX_PM`, `M1_RPM_MAX` |
| Power rate limit | 4000 ‰/s | `M1_POWER_SLEW_PM_S` |
| Top assist duties | 0 / 40 / 70 / 100 % | `M1_TOP_DUTY_PM` |
| PI defaults | kp 0.3, ki 4, band ±300 rpm | `m1_limits.h`, `m1_pi.c` |
| fan_state / heartbeat | 100 Hz / toggles every 5 ms | `M1_STATE_PERIOD_US`, `M1_HEARTBEAT_HALF_US` |
