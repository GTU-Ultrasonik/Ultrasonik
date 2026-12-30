# Demo inputs

Everything a visitor changes during the demo is in this folder. Save a file and the flight
is flown again; nothing has to be typed in a terminal.

How to write commands, every setting and every reason for a refusal: **`COMMANDS.md`**.

| File | What it sets |
|---|---|
| `1_waves.toml` | every mode; every change accepted and joined without a jump |
| `2_refusals.toml` | five refusals with their reasons; the top blower makes a refused command possible |
| `3_game.toml` | the zone game with a simulated player: countdown, scoring, game over, wave again |
| `4_fault.toml` | a fault of the control board: the ball falls, the twin shows FAULT |
| `5_hand.toml` | hand tracking: the ball goes to the height of a simulated hand and stays when it is gone |
| `scenario_easy.toml` | 60 s flight, 9 commands, 1 refused |
| `scenario_hard.toml` | 120 s flight, every mode, 30 commands, 5 refused |
| `scenario_game.toml` | 70 s flight: the zone game on and off, with a simulated player; M4 keeps the settings sent during the game |
| `scenario_blank.toml` | no commands: for writing your own |
| `model_parameters.json` | the model M4 believes in (trajectory checks, feed-forward, ghost ball) |
| `sessions/last_scenario.jsonl` | the last flight of `m4 scenario` (`m4_twin` shows it) |
| `sessions/sample_with_fault.jsonl` | a short fixed example: idle, launch, hold, sine and a fault at the end |

Any file in `sessions/` opens with `m4_twin FILE`, or by dropping it on the twin's window.

Start once (from the module folder; `m4` is `build/m4`):

```
m4 scenario demo/1_waves.toml --watch
m4_twin                           # in a second terminal
```

To switch scenario, stop with Ctrl+C and start again with the other file. More scenarios can
be added next to these; the format is explained in `COMMANDS.md`.

`model_parameters.json` is a copy of a fit of synthetic data. The trajectory and model
programs use their own file (`data/model_parameters.json`, made by `m4 fit`);
changing this one affects only the demo flights. The ball itself flies on the simulated rig,
so it does not change with this file; what changes is what M4 believes: which commands are
accepted, the feed-forward and the ghost ball.
