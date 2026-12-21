"""Runs every HIL scenario against the REAL control board and saves the results.

    python standins/hil/run_board_hil.py             # all scenarios (~5 min)
    python standins/hil/run_board_hil.py --r33 600   # plus R3.3: 10 min with Wi-Fi traffic

Needs config/hil_config.json (ports) and the board flashed with the esp32 build.
The same limits as the virtual-board tests are checked. Fault times are measured on
the M1 serial link (the board's fan_cmd loses its enable flag), not from the status over
Wi-Fi, which adds up to 33 ms of status period plus the network delay. Before every run
the board is restarted through its EN pin, so each run starts from power-up. Results:
reports/generated/hil_board_<os>_<time>.json, plus each scenario's CSV log.
"""
from __future__ import annotations

import argparse
import json
import math
import platform
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import hil_sim  # noqa: E402

# name, hil_sim arguments, checks (key, op, limit)
RUNS = [
    ("hold_bad_data", ["--scenario", "hold", "--duration", "35", "--settle", "15", "--noise-mm", "5", "--drop", "0.05"],
     [("mean_err_mm", "<=", 30), ("p2p_mm", "<=", 50)]),
    ("step", ["--scenario", "step", "--duration", "30", "--settle", "15"],
     [("overshoot_mm", "<", 50), ("settle_s", "<=", 4), ("mean_err_mm", "<=", 20), ("p2p_mm", "<=", 30)]),
    # T3.7 allows network delays up to 150 ms in total. The real Wi-Fi already adds its own
    # delay (measured and reported as net_delay_ms), so only 50 ms of random delay is added.
    ("targets", ["--scenario", "targets", "--duration", "40", "--settle", "15", "--max-delay", "0.050"],
     [("target_err_max_mm", "<=", 5)]),
    ("commands", ["--scenario", "commands", "--duration", "18", "--settle", "15"], []),
    ("camera_loss", ["--scenario", "camera_loss", "--duration", "16", "--fault-at", "10"],
     [("off_after_loss_ms", "<=", 200), ("in_fault_until_reset", "==", True)]),
    ("bridged_only", ["--scenario", "bridged_only", "--duration", "16", "--fault-at", "10"],
     [("off_after_loss_ms", "<=", 200), ("in_fault_until_reset", "==", True)]),
    ("m1_fault", ["--scenario", "m1_fault", "--duration", "16", "--fault-at", "10"],
     [("off_after_loss_ms", "<=", 100), ("in_fault_until_reset", "==", True)]),
    ("estop", ["--scenario", "estop", "--duration", "16", "--fault-at", "10"],
     [("off_after_loss_ms", "<=", 100), ("in_fault_until_reset", "==", True)]),
    ("fan_state_lost", ["--scenario", "fan_state_lost", "--duration", "16", "--fault-at", "10"],
     [("off_after_loss_ms", "<=", 100), ("in_fault_until_reset", "==", True)]),
    # A script plays the game board on the second USB-UART adapter (game_port, GPIO26/27);
    # the checks are hil_sim.game_checks. Ends in Idle: the operator's Stop after game over.
    ("game", ["--scenario", "game"], []),
]


def check(r: dict, key: str, op: str, limit) -> bool:
    v = r.get(key)
    if type(limit) is bool:
        return v is limit
    if type(v) not in (int, float) or not math.isfinite(v) or v < 0:
        return False
    return {"<=": v <= limit, "<": v < limit, ">=": v >= limit, "==": v == limit}[op]


def r33_pass(result: dict) -> bool:
    diag = result.get("board_diag") or {}
    return (result.get("mode") == "serial"
            and check(result, "simulated_elapsed_s", ">=", 600)
            and check(result, "net_load_sent", ">=", 1)
            and check(diag, "heights_used", ">=", 1)
            and check(diag, "lat_max_us", "<=", 5000)
            and check(diag, "lat_over_5ms", "==", 0)
            and check(diag, "heights_lost", "==", 0))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--r33", type=float, default=0, help="also run R3.3 for this many seconds (600 = 10 min)")
    ap.add_argument("--net-load", type=float, default=100, help="R3.3 extra UDP datagrams/s to the board")
    ap.add_argument("--only", nargs="*", help="run only these scenarios")
    ap.add_argument("--no-game", action="store_true", help="skip the game scenario (no adapter on GPIO26/27)")
    args = ap.parse_args()
    if args.no_game:
        RUNS[:] = [r for r in RUNS if r[0] != "game"]

    runs = [r for r in RUNS if not args.only or r[0] in args.only]
    if args.r33:
        runs.append(("r33_latency", ["--scenario", "targets", "--duration", str(args.r33), "--settle", "15",
                                     "--max-delay", "0.050", "--net-load", str(args.net_load)], []))
    out, all_ok = {}, True
    for name, argv, checks in runs:
        print(f"--- {name}", flush=True)
        res = hil_sim.run(hil_sim.parse_args(argv + ["--seed", "21"])).__dict__
        diag = res.get("board_diag") or {}
        final = "Idle" if name == "game" else "Run"
        ok = res["final_state"] == final and res["board_restarts"] == 0 and res["crc_errors"] == 0
        results = []
        if name == "game":
            for c in (res.get("game") or {}).get("checks", []):
                ok &= c["pass"]
                results.append(f"{c['check']}: {'PASS' if c['pass'] else 'FAIL'}")
            if not res.get("game"):
                ok = False
        for key, op, limit in checks:
            c = check(res, key, op, limit)
            ok &= c
            results.append(f"{key}={res.get(key)} {op} {limit}: {'PASS' if c else 'FAIL'}")
        if name in hil_sim.FAULT_SCENARIOS:
            cause = "no_height" if name in ("camera_loss", "bridged_only") else name
            c = (res.get("pre_fault_running") is True and res.get("disabled_command_zero") is True
                 and res.get("unexpected_reenable") is False and res.get("fault_cause") == cause)
            ok &= c
            results.append(f"expected cause {cause}, prior Run and zero disabled output held until Reset: "
                           f"{'PASS' if c else 'FAIL'}")
        if name == "r33_latency":  # R3.3: every height used within 5 ms, none lost
            c = r33_pass(res)
            ok &= c
            results.append(f"lat_max_us={diag.get('lat_max_us')} lat_over_5ms={diag.get('lat_over_5ms')} "
                           f"heights_lost={diag.get('heights_lost')} heights_used={diag.get('heights_used')} "
                           f"elapsed_s={res.get('simulated_elapsed_s')} load_sent={res.get('net_load_sent')}: "
                           f"{'PASS' if c else 'FAIL'}")
        if name == "commands":
            reasons = [a.get("reason") for a in res["acks"][2:]]
            c = reasons == ["ok", "read_only", "out_of_range", "wrong_state"]
            ok &= c
            results.append(f"ack reasons {reasons}: {'PASS' if c else 'FAIL'}")
        res["checks"], res["pass"] = results, ok
        all_ok &= ok
        out[name] = res
        print(f"    {'PASS' if ok else 'FAIL'}  final={res['final_state']} restarts={res['board_restarts']} "
              f"lat_max_us={diag.get('lat_max_us')} wifi_delay_ms={res.get('net_delay_ms')} "
              f"udp_dropped={res.get('udp_send_dropped')} | " + " | ".join(results), flush=True)
        time.sleep(1.0)

    dst = hil_sim.MODULE / "reports" / "generated" / (
        time.strftime(f"hil_board_{platform.system().lower()}_%Y-%m-%d_%H-%M-%S") + f"_{time.time_ns()}.json"
    )
    dst.write_text(json.dumps(out, indent=2, default=str), encoding="utf-8")
    print(f"\n{'ALL PASS' if all_ok else 'SOME FAILED'}  ->  {dst}")
    print(f"Evidence: {dst}", flush=True)
    return 0 if all_ok else 1


if __name__ == "__main__":
    sys.exit(main())
