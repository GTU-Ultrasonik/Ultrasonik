# M4 stand-ins

The stand-ins that replace the partner modules are part of the M4 Python package and its
scripts, so they share the wire layer and the configuration with the real programs:

| Stand-in | Plays | Where |
|---|---|---|
| Local receiver: receives `target_points`, logs them and checks rate, horizon and gaps | control board (M3) | `scripts/local_receiver.py`, `src/ultrasonik_m4/standins.py` |
| Command sender: sends one `command` and prints the `ack` | gateway (M5) | `scripts/send_command.py`, `src/ultrasonik_m4/standins.py` |
| Status player: replays recorded `status` messages into the model program | control board (M3) | `src/ultrasonik_m4/standins.py` |
| Synthetic characterization dataset from known coefficients | M1 dataset | `scripts/make_synthetic_dataset.py`, `src/ultrasonik_m4/dataset.py` |
| Synthetic session file | live rig and gateway | `scripts/make_synthetic_session.py`, `src/ultrasonik_m4/synthetic.py` |
| Mock gateway for the twin's browser tests | gateway (M5) | `twin/tests/support/mock-gateway.ts` |
