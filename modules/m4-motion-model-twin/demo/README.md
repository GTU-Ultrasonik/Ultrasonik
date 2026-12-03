# Demo inputs

Everything a visitor changes during the demo is in this folder. Save a file and the flight
is flown again; nothing has to be typed in a terminal.

| File | What it sets |
|---|---|
| `scenario_easy.toml` | 60 s flight, 9 commands, 1 refused |
| `scenario_hard.toml` | 120 s flight, every mode, 29 commands, 5 refused |
| `scenario_game.toml` | 70 s flight: the zone game on and off, with a simulated player; M4 keeps the settings sent during the game |
| `scenario_blank.toml` | no commands: for writing your own |
| `model_parameters.json` | the model M4 believes in (trajectory checks, feed-forward, ghost ball) |
| `sessions/last_scenario.jsonl` | the last flight of `run_scenario.py` (the one "Scenario" shows) |
| `sessions/sample_with_fault.jsonl` | a short fixed example: idle, launch, hold, sine and a fault at the end |

The files in `sessions/` open on the twin page with "Open session file" (or drop one on the
page). A file opened this way is shown as it is; press "Scenario" to go back to the scenario
that follows every save.

Start once (from the module folder):

```
python scripts/run_scenario.py --watch --scenario demo/scenario_easy.toml
cd twin  then  npm run dev        # open http://127.0.0.1:5174/ and press "Scenario"
```

To switch scenario, stop with Ctrl+C and start again with the other file. More scenarios can
be added next to these; the format is explained in the comments of `scenario_easy.toml`.

`model_parameters.json` is a copy of a fit of synthetic data. The trajectory and model
programs use their own file (`data/model_parameters.json`, made by `scripts/fit_model.py`);
changing this one affects only the demo flights. The ball itself flies on the simulated rig,
so it does not change with this file; what changes is what M4 believes: which commands are
accepted, the feed-forward and the ghost ball.
