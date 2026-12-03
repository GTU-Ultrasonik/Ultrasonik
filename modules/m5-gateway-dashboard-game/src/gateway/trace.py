"""Dashboard-to-ball trace (IT-07, T5.9b).

For one parameter change in a session log it finds five events, all on the
gateway's receive clock:
  1. the command sent to the module      (dir out, type command)
  2. its ack                             (same request_id)
  3. the target change in M3's status    (target_mm moves by more than 1 mm)
  4. the blower-speed change in status   (rpm moves by more than max(50 rpm, 3 %))
  5. the ball within 20 mm of the new target in height (filtered, else raw)

    python src/gateway/trace.py LOG [--param target_mm | --request-id N] [--out DIR]

Writes trace_<request_id>.md / .csv and, if matplotlib is installed, a PNG with
the five events on one graph. The times show order and spacing; on their own
they support, but do not prove, that the change caused the movement.
"""
from __future__ import annotations

import argparse
import csv
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Any

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    __package__ = "gateway"

from .session_log import read_log  # noqa: E402

EVENTS = ("command", "ack", "target_change", "speed_change", "ball_at_target")
BALL_TOL_MM = 20.0
TARGET_TOL_MM = 1.0


@dataclass
class TraceResult:
    request_id: int
    param: str | None
    value: Any
    times: dict[str, float | None]
    new_target: float | None
    series: dict[str, list[tuple[float, float]]]

    @property
    def complete(self) -> bool:
        return all(self.times[e] is not None for e in EVENTS)

    @property
    def in_order(self) -> bool:
        ts = [self.times[e] for e in EVENTS]
        return self.complete and all(a <= b for a, b in zip(ts, ts[1:]))  # type: ignore[operator]


def _height(msg: dict[str, Any]) -> float | None:
    if msg.get("filt_valid") and msg.get("filt_mm") is not None:
        return float(msg["filt_mm"])
    if msg.get("raw_valid") and msg.get("raw_mm") is not None:
        return float(msg["raw_mm"])
    return None


def trace(records: list[dict[str, Any]], param: str | None = None, request_id: int | None = None,
          occurrence: int = 0) -> TraceResult | None:
    cmds = [r for r in records if r.get("dir") == "out" and r["msg"].get("type") == "command"
            and (request_id is None or r["msg"].get("request_id") == request_id)
            and (param is None or r["msg"].get("param") == param)]
    if len(cmds) <= occurrence:
        return None
    c = cmds[occurrence]
    t_cmd = c["rx"]
    rid = c["msg"]["request_id"]
    module = c["peer"]
    times: dict[str, float | None] = {e: None for e in EVENTS}
    times["command"] = t_cmd
    before = [r for r in records if r["rx"] <= t_cmd and r["msg"].get("type") == "status"]
    target0 = before[-1]["msg"].get("target_mm") if before else None
    rpm0 = before[-1]["msg"].get("rpm") if before else None
    new_target = None
    series: dict[str, list[tuple[float, float]]] = {"target": [], "rpm": [], "height": []}
    for r in records:
        msg, rx = r["msg"], r["rx"]
        if msg.get("type") == "status":
            if msg.get("target_mm") is not None:
                series["target"].append((rx, msg["target_mm"]))
            series["rpm"].append((rx, msg.get("rpm", 0)))
        elif msg.get("type") == "height":
            hh = _height(msg)
            if hh is not None:
                series["height"].append((rx, hh))
        if rx < t_cmd:
            continue
        typ = msg.get("type")
        if times["ack"] is None and typ == "ack" and msg.get("request_id") == rid and r["peer"] == module:
            times["ack"] = rx
        if typ == "status" and times["ack"] is not None:
            tm = msg.get("target_mm")
            if times["target_change"] is None and tm is not None and target0 is not None \
                    and abs(tm - target0) > TARGET_TOL_MM:
                times["target_change"] = rx
                new_target = tm
            rpm = msg.get("rpm")
            if times["speed_change"] is None and times["target_change"] is not None and rpm is not None \
                    and rpm0 is not None and abs(rpm - rpm0) > max(50.0, 0.03 * abs(rpm0)):
                times["speed_change"] = rx
            if new_target is not None and tm is not None:
                new_target = tm
        if typ == "height" and times["speed_change"] is not None and times["ball_at_target"] is None \
                and new_target is not None:
            hh = _height(msg)
            if hh is not None and abs(hh - new_target) <= BALL_TOL_MM:
                times["ball_at_target"] = rx
    return TraceResult(rid, c["msg"].get("param"), c["msg"].get("value"), times, new_target, series)


def write_outputs(res: TraceResult, out_dir: Path) -> list[Path]:
    out_dir.mkdir(parents=True, exist_ok=True)
    stem = out_dir / f"trace_{res.request_id}"
    t0 = res.times["command"] or 0.0
    rows = [(e, res.times[e], None if res.times[e] is None else res.times[e] - t0) for e in EVENTS]
    with open(stem.with_suffix(".csv"), "w", newline="", encoding="utf-8") as fh:
        w = csv.writer(fh)
        w.writerow(["event", "rx_ms", "since_command_ms"])
        for e, rx, d in rows:
            w.writerow([e, "" if rx is None else f"{rx:.1f}", "" if d is None else f"{d:.1f}"])
    md = [f"# Dashboard-to-ball trace — request {res.request_id}", "",
          f"Change: `{res.param}` → {res.value}; new target {res.new_target} mm. "
          f"All times on the gateway's receive clock.", "",
          "| # | Event | rx (ms) | since command (ms) |", "|---|---|---|---|"]
    for i, (e, rx, d) in enumerate(rows, 1):
        md.append(f"| {i} | {e} | {'—' if rx is None else f'{rx:.1f}'} | {'—' if d is None else f'{d:.1f}'} |")
    md += ["", f"Complete: {'yes' if res.complete else 'no'}; in order: {'yes' if res.in_order else 'no'}."]
    stem.with_suffix(".md").write_text("\n".join(md) + "\n", encoding="utf-8")
    written = [stem.with_suffix(".csv"), stem.with_suffix(".md")]
    try:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
    except ImportError:
        return written
    lo = t0 - 1000
    hi = max([t for t in res.times.values() if t is not None] + [t0]) + 1500
    fig, ax = plt.subplots(figsize=(11.5, 4.5))
    for name, style in (("target", "-"), ("height", "-")):
        pts = [(t - t0, v) for t, v in res.series[name] if lo <= t <= hi]
        if pts:
            ax.plot([p[0] for p in pts], [p[1] for p in pts], style, label=f"{name} (mm)")
    ax2 = ax.twinx()
    pts = [(t - t0, v) for t, v in res.series["rpm"] if lo <= t <= hi]
    if pts:
        ax2.plot([p[0] for p in pts], [p[1] for p in pts], ":", color="grey", label="blower (rpm)")
    ax2.set_ylabel("rpm")
    for i, e in enumerate(EVENTS):
        if res.times[e] is not None:
            x = res.times[e] - t0
            ax.axvline(x, color=f"C{i + 2}", lw=1.2, ls="--", label=f"{i + 1} {e} (+{x:.0f} ms)")
    ax.set_xlabel("ms since command (gateway clock)")
    ax.set_ylabel("mm")
    lines = ax.get_legend_handles_labels()
    lines2 = ax2.get_legend_handles_labels()
    ax.legend(lines[0] + lines2[0], lines[1] + lines2[1], loc="center left", bbox_to_anchor=(1.12, 0.5), fontsize=8)
    ax.set_title(f"IT-07 trace: {res.param} → {res.value}")
    fig.tight_layout()
    fig.savefig(stem.with_suffix(".png"), dpi=110)
    plt.close(fig)
    written.append(stem.with_suffix(".png"))
    return written


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("log", type=Path)
    ap.add_argument("--param", default=None)
    ap.add_argument("--request-id", type=int, default=None)
    ap.add_argument("--occurrence", type=int, default=0, help="which matching change (0 = first)")
    ap.add_argument("--out", type=Path, default=Path("."))
    args = ap.parse_args()
    _, recs = read_log(args.log)
    res = trace(list(recs), args.param, args.request_id, args.occurrence)
    if res is None:
        print("no matching command in the log")
        return 1
    for p in write_outputs(res, args.out):
        print(p)
    print("complete" if res.complete else "INCOMPLETE", "in order" if res.in_order else "")
    return 0 if res.complete and res.in_order else 1


if __name__ == "__main__":
    sys.exit(main())
