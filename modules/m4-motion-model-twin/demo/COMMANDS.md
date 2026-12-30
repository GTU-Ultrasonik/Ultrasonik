# Writing commands for M4

In the real system the gateway (M5) sends commands to M4. In this demo a **scenario file**
does it (through the same checks): you write which command is sent at which second, save the file, and the flight is
simulated again. The twin (`m4_twin`) opens the new flight by itself.

```
m4 scenario demo/1_waves.toml --watch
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
| `centre` | 100 to 900 (mm) | 500 | height the ball holds, or the middle of the wave |
| `upper_amplitude` | 0 to 400 (mm) | 150 | how far the wave goes above the centre (sine: above and below) |
| `lower_amplitude` | 0 to 400 (mm) | 150 | how far the wave goes below the centre (asymmetric only) |
| `frequency` | 0.05 to 0.5 (Hz) | 0.2 | waves per second |
| `rise_fall_ratio` | 0.2 to 1 | 0.5 | rise time / fall time (asymmetric only); 0.5 = the rise takes half as long as the fall |
| `top_assist` | 0 to 1000 | 0 | how much the top blower may help (0 = never, 1000 = fully) |
| `feed_forward` | 0 or 1 | 1 | 1 = the blower speed a motion needs is sent along with the heights |

The simulated rig of the scenarios is stronger than the real one. On the rig `m4 trajectory` keeps to
the limits in `config/m4.toml`: heights of 150 to 800 mm and waves of at most 100 mm/s, because M3
moves its target no faster. A sine of 150 mm is then accepted up to 0.1 Hz.

The dashboard shows the same settings in the contract's names and units (`amp_up_mm`, `freq_hz`;
`top_assist` from 0 to 1). The ranges are the contract's.

**Modes:** `hold` keeps the ball at `centre`. `sine` is a smooth wave. `asymmetric` rises and
falls at different speeds. `game` is the zone game: the player flies the ball with a knob;
M4 stops its wave and keeps the settings sent meanwhile for when the game ends.

**When a change takes effect:** a new centre or frequency starts at once and is joined
smoothly. A new amplitude, ratio or mode starts at the next lowest point of the wave, so at
0.2 Hz it can take up to 5 s.

## A hand to follow

On the rig the camera module (M2) measures a hand beside the tube and sends its height to M4 as the new
centre. In a scenario `[[hand]]` blocks say where the hand is, and M2's part is simulated:

```toml
[[hand]]
at_s = 5
height = 500                                 # a hand comes to the tube at 500 mm

[[hand]]
at_s = 8
height = 700                                 # it has moved up smoothly by then

[[hand]]
at_s = 12                                    # no height: the hand is taken away
```

- Between two heights the hand moves smoothly. To hold it still, write the same height twice.
- The blocks are in the order of their times; heights are 0 to 1000 mm.
- As on the rig, the ball follows after the hand was seen for a quarter of a second, the target stays
  between 100 and 900 mm, and the ball stays where it is when the hand is gone.
- With a `[[hand]]` block hand mode is on for the whole flight: the ball holds and starts no wave. Do not
  mix it with `centre` or `mode` in a `[[command]]`, both would move the ball.
- The answer says how far the ball is behind the hand, for example `The ball follows the hand 0.5 s later,
  15 mm beside its way (RMS)`.

## Why a command is refused

The terminal and the twin show the reason; the ball keeps the last good setting.

| You write | Answer |
|---|---|
| `frequency = 0.7` | outside the offered range 0.02 to 0.5 Hz |
| `centre = 900` (wave of 150 mm) | peak 1050 mm is above the usable maximum 950 mm |
| `centre = 100` (wave of 100 mm) | trough 0 mm is below the usable minimum 50 mm |
| `upper_amplitude = 300` at 0.4 Hz | the blowers cannot accelerate the ball that fast; with `top_assist = 1000` it is accepted |
| `mode = "circle"` | unknown mode; use hold, sine, asymmetric or game |
| `rise_fall_ratio = 3` | outside the range 0.2 to 1 |
| `top_assist = 1500` | outside the range (the contract's 0 to 1) |
| `frequency = "fast"` | must be a number |

## When the file is not flown at all

The terminal says what is wrong and which line; fix it and save again.

| Mistake | Message |
|---|---|
| a misspelt setting, e.g. `amplitude = 50` | unknown setting 'amplitude'; allowed: mode, centre, ... |
| `duration_s` written after a `[[command]]` | unknown setting 'duration_s'; allowed: mode, centre, ... (it belongs above the first `[[command]]`) |
| `at_s = 40` in a 30 s flight | at_s 40 is outside the flight (0 to 30 s) |
| `[[hand]]` blocks out of order | hand 3: the [[hand]] blocks must be in the order of their times |
| `mode = sine` (no quotes) | not valid TOML (line and column) |

## Ready-made scenarios

| File | Shows |
|---|---|
| `1_waves.toml` | every mode; every change accepted and joined without a jump |
| `2_refusals.toml` | five refusals with their reasons; the top blower makes a refused command possible |
| `3_game.toml` | the zone game with a simulated player: countdown, scoring, game over, wave again |
| `4_fault.toml` | a fault of the control board: the ball falls, the twin shows FAULT |
| `5_hand.toml` | hand tracking: the ball follows a simulated hand and stays when it is taken away |
| `scenario_blank.toml` | empty: write your own |

## The model file

`demo/model_parameters.json` is what M4 believes about the rig. It changes M4's decisions,
not the ball. For example `"bottom_max_rpm": 3300` (a weaker blower) makes fast waves
refused; `"hover_rpm": 2950` (a wrong model) makes the ghost ball drift away from the ball.
A broken or missing file: M4 uses its built-in values and says so.
