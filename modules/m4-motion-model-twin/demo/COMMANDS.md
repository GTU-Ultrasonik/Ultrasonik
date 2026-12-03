# Writing commands for M4

In the real system the gateway (M5) sends commands to M4. In this demo a **scenario file**
does it: you write which command is sent at which second, save the file, and the flight is
simulated again. The twin page opens the new flight by itself within 2 seconds.

```
python scripts/run_scenario.py --watch --scenario demo/1_waves.toml
```

## A scenario file

```toml
duration_s = 60                              # length of the flight, 5 to 600 s
model_file = "demo/model_parameters.json"    # what M4 believes about the rig
noise_mm = 1.0                               # camera noise, 0 to 20 mm
# fault_at_s = 50                            # optional: the control board reports a fault

[[command]]                                  # one command block
at_s = 5                                     # sent at 5 s
mode = "sine"                                # the setting and its new value

[[command]]
at_s = 15
upper_amplitude = 200
frequency = 0.2                              # two settings at once: sent one after the other
```

- The ball is launched at 1 s and holds 500 mm until the first command.
- Lines starting with `#` are comments.
- Text values go in quotes (`"sine"`), numbers without (`0.2`).
- The four lines at the top belong to the whole flight: write them **above** the first
  `[[command]]`. A line after `[[command]]` belongs to that command.
- Several settings in one block are sent one after the other at the same moment; each one is
  accepted or refused on its own.

## Settings

| Setting | Values | Start value | Meaning |
|---|---|---|---|
| `mode` | `"hold"`, `"sine"`, `"asymmetric"`, `"game"` | `"hold"` | what the ball does |
| `centre` | 50 to 950 (mm) | 500 | height the ball holds, or the middle of the wave |
| `upper_amplitude` | 0 or more (mm) | 100 | how far the wave goes above the centre (sine: above and below) |
| `lower_amplitude` | 0 or more (mm) | 100 | how far the wave goes below the centre (asymmetric only) |
| `frequency` | 0.02 to 0.5 (Hz) | 0.1 | waves per second |
| `rise_fall_ratio` | 0.1 to 10 | 1 | rise time / fall time (asymmetric only); 3 = slow rise, fast fall |
| `top_assist` | 0 to 1000 | 0 | how much the top blower may help (0 = never, 1000 = fully) |

**Modes:** `hold` keeps the ball at `centre`. `sine` is a smooth wave. `asymmetric` rises and
falls at different speeds. `game` is the zone game: the player flies the ball with a knob;
M4 stops its wave and keeps the settings sent meanwhile for when the game ends.

**When a change takes effect:** a new centre or frequency starts at once and is joined
smoothly. A new amplitude, ratio or mode starts at the next lowest point of the wave, so at
0.1 Hz it can take up to 10 s.

## Why a command is refused

The terminal and the twin show the reason; the ball keeps the last good setting.

| You write | Answer |
|---|---|
| `frequency = 0.7` | outside the offered range 0.02 to 0.5 Hz |
| `centre = 900` (wave of 150 mm) | peak 1050 mm is above the usable maximum 950 mm |
| `centre = 100` (wave of 100 mm) | trough 0 mm is below the usable minimum 50 mm |
| `upper_amplitude = 300` at 0.4 Hz | the blowers cannot accelerate the ball that fast; with `top_assist = 1000` it is accepted |
| `mode = "circle"` | unknown mode; use hold, sine, asymmetric or game |
| `rise_fall_ratio = 20` | outside the range 0.1 to 10 |
| `top_assist = 1500` | outside the range 0 to 1000 |
| `frequency = "fast"` | must be a number |

## When the file is not flown at all

The terminal says what is wrong and which line; fix it and save again.

| Mistake | Message |
|---|---|
| a misspelt setting, e.g. `amplitude = 50` | unknown setting 'amplitude'; allowed: mode, centre, ... |
| `duration_s` written after a `[[command]]` | it belongs to the whole flight; write it above the first [[command]] |
| `at_s = 40` in a 30 s flight | at_s 40 is outside the flight (0 to 30 s) |
| `mode = sine` (no quotes) | not valid TOML (line and column) |

## Ready-made scenarios

| File | Shows |
|---|---|
| `1_waves.toml` | every mode; every change accepted and joined without a jump |
| `2_refusals.toml` | five refusals with their reasons; the top blower makes a refused command possible |
| `3_game.toml` | the zone game with a simulated player: countdown, scoring, game over, wave again |
| `4_fault.toml` | a fault of the control board: the ball falls, the twin shows FAULT |
| `scenario_blank.toml` | empty: write your own |

## The model file

`demo/model_parameters.json` is what M4 believes about the rig. It changes M4's decisions,
not the ball. For example `"bottom_max_rpm": 3300` (a weaker blower) makes fast waves
refused; `"hover_rpm": 2950` (a wrong model) makes the ghost ball drift away from the ball.
A broken or missing file: M4 uses its built-in values and says so.
