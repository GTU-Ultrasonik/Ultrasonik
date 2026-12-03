# M5 verification — commit b40e011 — 2026-11-30

`python tests/run_all.py` on Linux (quick durations), from a clean checkout of commit `b40e011`.
Every R5.x S-level requirement passed. All results are stand-alone (S level): mock modules, a recorded
session and the virtual game board; no rig, no real module, no game board.

- [report_linux.md](report_linux.md): every requirement, limit, measured value and result
- [trace/](trace/): dashboard-to-ball trace (IT-07 script) on `fixtures/session_demo.jsonl`

Windows: run by CI (`.github/workflows/m5-gateway-dashboard-game.yml`) once the branch is pushed.
Not run: `--long` (10 min) durations for R5.3 and R5.9; B/R tests (game board, rig).
