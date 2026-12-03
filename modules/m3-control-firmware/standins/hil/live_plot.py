"""Live plot for the HIL simulator (demo), and replay of a saved run.

    python standins/hil/hil_sim.py --virtual ./vboard --scenario m1_fault --plot   # live, real time
    python standins/hil/hil_sim.py --scenario manual --plot   # control panel (real board)
    python standins/hil/live_plot.py reports/generated/hil_m1_fault_virtual_<time>.csv

Top: true height (the simulator knows it), the height the board receives, the
target the board is using (from its status) and the reference. Bottom: wanted and
measured blower speed. The board state is shaded (green run, blue launch, red
fault) and every state change is labelled. Only for watching: the tests and the
report never import this file.

Scenario "manual" adds a control panel on the right. It stands in for the M5 operator
and M4 (it is NOT the M5 dashboard): Reset / Start / Stop as JSON commands, the hold
level as M4's target_points (slider or Up/Down), and failures injected into the
simulated M1 and camera. Keys: Up/Down level +-50 mm, s Stop, g Start.
"""
from __future__ import annotations

import csv
import sys
import queue
import threading
from collections import deque
from pathlib import Path

import matplotlib.pyplot as plt
from matplotlib.animation import FuncAnimation
from matplotlib.widgets import Button, CheckButtons, Slider

WINDOW_S = 30.0  # every demo run (<= 30 s) fits; at the end the whole run is shown
STATE_COLOURS = {"Run": "#d8f0d8", "Launch": "#d8e4f8", "Fault": "#f8d8d8", "Idle": "#eeeeee"}


def _setup(title: str, panel: bool = False):
    fig, (ax_h, ax_n) = plt.subplots(2, 1, sharex=True, figsize=(14.5, 7.5) if panel else (11, 7),
                                     height_ratios=[3, 2])
    if panel:
        fig.subplots_adjust(left=0.06, right=0.70, top=0.92, bottom=0.08)
    fig.suptitle(title)
    lines = {
        "h": ax_h.plot([], [], color="black", lw=1.6, label="true simulated height")[0],
        "meas": ax_h.plot([], [], ".", color="tab:orange", ms=2, label="last M2 stand-in filtered height")[0],
        "board_target": ax_h.plot([], [], color="tab:blue", lw=1.2, label="board's target (status)")[0],
        "ref": ax_h.plot([], [], "--", color="tab:gray", lw=1, label="reference")[0],
        "rpm_cmd": ax_n.plot([], [], color="tab:red", lw=1.2, label="M1 stand-in applied target")[0],
        "rpm": ax_n.plot([], [], color="tab:green", lw=1.2, label="simulated blower speed")[0],
    }
    ax_h.set_ylabel("height (mm)")
    ax_h.set_ylim(0, 960)
    ax_h.legend(loc="upper left", fontsize=8)
    ax_h.grid(alpha=0.3)
    ax_n.set_ylabel("speed (rpm)")
    ax_n.set_xlabel("time (s)")
    ax_n.set_ylim(0, 6200)
    ax_n.legend(loc="upper left", fontsize=8)
    ax_n.grid(alpha=0.3)
    state_text = ax_h.text(0.99, 0.97, "", transform=ax_h.transAxes, ha="right", va="top", fontsize=12,
                           bbox={"facecolor": "white", "alpha": 0.8})
    return fig, ax_h, ax_n, lines, state_text


def _draw_states(ax_h, ax_n, samples, drawn: list) -> None:
    for artist in drawn:
        artist.remove()
    drawn.clear()
    if not samples:
        return
    start, state = samples[0]["t"], samples[0]["state"]
    k = 0  # labels of quick changes (Idle, Launch, Run) are staggered so they do not overlap
    for s in list(samples)[1:] + [None]:
        if s is None or s["state"] != state:
            end = samples[-1]["t"] if s is None else s["t"]
            colour = STATE_COLOURS.get(state)
            if colour:
                for ax in (ax_h, ax_n):
                    drawn.append(ax.axvspan(start, end, color=colour, lw=0, zorder=0))
            if s is not None:
                drawn.append(ax_h.text(s["t"], 930 - 45 * (k % 3), f" {s['state']}", fontsize=8, va="top"))
                k += 1
                start, state = s["t"], s["state"]


def _update(samples, lines, ax_h, ax_n, state_text, drawn, window: float | None):
    if not samples:
        return
    data = list(samples)
    t = [s["t"] for s in data]
    for key, line in lines.items():
        xs, ys = [], []
        for s in data:
            if s.get(key) is not None and s[key] != "":
                xs.append(s["t"])
                ys.append(float(s[key]))
        line.set_data(xs, ys)
    t1 = t[-1]
    t0 = max(0.0, t1 - window) if window else 0.0
    ax_h.set_xlim(t0, max(t0 + 1.0, t1 + (0.5 if window else 0.0)))
    _draw_states(ax_h, ax_n, [s for s in data if s["t"] >= t0], drawn)
    last = data[-1]
    state_text.set_text(f"{last['state'] or '?'}   h {last['h']:.0f} mm")


MANUAL_STEP_MM, MANUAL_MIN_MM, MANUAL_MAX_MM = 50.0, 100.0, 850.0  # usable range of the board
FAULTS = ["Camera off", "Bridged only", "fan_state off", "M1 fault", "E-stop"]
FAULT_KEYS = ["camera_off", "bridged", "fan_state_off", "m1_fault", "estop"]
M1_STATES = ["off", "armed", "run", "fault", "E-stop"]


def _panel(fig, control: queue.Queue, level0: float):
    """Buttons, level slider, failure switches and a status box right of the plots."""
    w = {}

    def button(x, y, label, action, colour):
        ax = fig.add_axes((x, y, 0.08, 0.055))
        b = Button(ax, label, color=colour, hovercolor="#ffffff")
        b.on_clicked(lambda _e: control.put(action))
        w[label] = b

    w["operator_heading"] = fig.text(0.735, 0.885, "Operator (stands in for M5)", fontsize=10, weight="bold")
    button(0.735, 0.815, "Reset", ("reset",), "#f6e3b4")
    button(0.822, 0.815, "Start", ("start",), "#cdeccd")
    button(0.909, 0.815, "Stop", ("stop",), "#f4cccc")

    w["target_heading"] = fig.text(0.735, 0.765, "Hold level (stands in for M4: target_points)",
                                  fontsize=10, weight="bold")
    ax_s = fig.add_axes((0.755, 0.715, 0.20, 0.03))
    sl = Slider(ax_s, "", MANUAL_MIN_MM, MANUAL_MAX_MM, valinit=level0, valstep=10.0, valfmt="%.0f mm")
    last = [level0]

    def on_level(v):
        if abs(v - last[0]) >= 10.0:
            last[0] = v
            control.put(("target", float(v)))

    sl.on_changed(on_level)
    w["slider"] = sl

    fig.text(0.735, 0.655, "Failures (simulated M1 and camera)", fontsize=10, weight="bold")
    ax_c = fig.add_axes((0.735, 0.43, 0.254, 0.21))
    cb = CheckButtons(ax_c, FAULTS, [False] * len(FAULTS))

    def on_fault(label):
        k = FAULTS.index(label)
        control.put(("fault", FAULT_KEYS[k], cb.get_status()[k]))

    cb.on_clicked(on_fault)
    w["faults"] = cb

    fig.text(0.735, 0.385, "Control board (from its status)", fontsize=10, weight="bold")
    w["status"] = fig.text(0.735, 0.36, "waiting for the board ...", fontsize=10, family="monospace", va="top")
    return w


def _status_text(s: dict | None, virtual: bool = False) -> str:
    st = (s or {}).get("status") or {}
    if not st:
        return "waiting for the board ..."
    d = st.get("diag") or {}
    m1 = st.get("m1_state")
    def reading(value, unit):
        return f"{value:g} {unit}" if type(value) in (int, float) else "unavailable"

    lines = [
        f"state       {st.get('state', '?')}",
        f"fault       {st.get('fault', '?')}",
        f"height      {reading(st.get('h_used_mm'), 'mm')}",
        f"target      {reading(st.get('target_mm'), 'mm')}",
        f"wanted      {reading(st.get('n_wanted_rpm'), 'rpm')}",
        f"M1 state    {M1_STATES[m1] if type(m1) is int and 0 <= m1 < len(M1_STATES) else '?'}",
        f"stuck ball  {st.get('ball_stuck')}",
        f"heights     {d.get('heights_used', '?')} (lost {d.get('heights_lost', '?')})",
    ]
    if not virtual:
        lines.append(f"R3.3 worst  {reading(d.get('lat_max_us'), 'µs')}")
    a = (s or {}).get("last_ack")
    if a:
        lines.append(f"last ack    {a.get('cmd')}: {'ok' if a.get('ok') else 'REFUSED'} ({a.get('reason')})")
    if st.get("state") == "fault":  # Fault is only left by Reset (R3.2); returning data never restarts
        lines += ["", "Fault is latched: clear the cause,", "then Reset, then Start."]
    elif st.get("state") == "idle":
        lines += ["", "Idle: press Start to launch."]
    return "\n".join(lines)


def run_with_plot(run, args, *, panel_factory=None):
    """Runs the simulator in a thread and plots its samples live; returns its Result.

    Scenario "manual": control panel (see the module docstring). Closing the window ends the run."""
    samples: deque = deque(maxlen=int(60 * 100))  # last 60 s at 100 samples/s
    out: dict = {}
    manual = args.scenario == "manual"
    control: queue.Queue = queue.Queue()

    def worker():
        try:
            out["res"] = run(args, on_sample=samples.append, control=control if manual else None)
        except Exception as e:  # shown in the window title, the plot stays usable
            out["err"] = e

    th = threading.Thread(target=worker, daemon=True)
    if manual:  # free the keys we use from matplotlib's own shortcuts (s = save, g = grid)
        for k in ("keymap.save", "keymap.grid", "keymap.grid_minor"):
            plt.rcParams[k] = [x for x in plt.rcParams[k] if x not in ("s", "g", "G", "up", "down")]
    where = "virtual board" if args.virtual else "control board"
    title = f"M3 control board · HIL · {where}" if manual else f"M3 HIL · scenario {args.scenario} · {where}"
    fig, ax_h, ax_n, lines, state_text = _setup(title, panel=manual)
    drawn: list = []
    widgets = (panel_factory or _panel)(fig, control, args.target) if manual else {}

    def on_key(event):
        if event.key in ("up", "down") and widgets["slider"].active:
            sl = widgets["slider"]
            step = MANUAL_STEP_MM if event.key == "up" else -MANUAL_STEP_MM
            sl.set_val(min(MANUAL_MAX_MM, max(MANUAL_MIN_MM, sl.val + step)))
        elif event.key == "s":
            control.put(("stop",))
        elif event.key == "g":
            control.put(("start",))

    if manual:
        fig.canvas.mpl_connect("key_press_event", on_key)

    def tick(_):
        if not th.is_alive():
            # Finished: show the whole run once and stop redrawing, so the toolbar's
            # zoom and pan can be used to point at any part of it.
            _update(samples, lines, ax_h, ax_n, state_text, drawn, None)
            fig.suptitle(f"{title} · finished" + (f" · ERROR {out['err']}" if "err" in out else ""))
            anim.event_source.stop()
            fig.canvas.draw_idle()
        else:
            _update(samples, lines, ax_h, ax_n, state_text, drawn, WINDOW_S)
            if manual and samples:
                widgets["status"].set_text(_status_text(samples[-1], bool(args.virtual)))
        return list(lines.values())

    anim = FuncAnimation(fig, tick, interval=100, cache_frame_data=False)
    th.start()
    plt.show()  # returns when the window is closed
    if manual and th.is_alive():  # manual runs end with the window
        control.put(("quit",))
        th.join(timeout=10)
    if th.is_alive():  # window closed before the end: stop here, the CSV so far is in reports/
        raise SystemExit(f"window closed before the end of the run (log so far: reports/hil_{args.scenario}_*.csv)")
    th.join()
    if "err" in out:
        raise out["err"]
    return out["res"]


def _load_csv(csv_path: Path) -> list[dict]:
    rows = []
    with csv_path.open(encoding="utf-8") as fh:
        for r in csv.DictReader(fh):
            rows.append({"t": float(r["t_s"]), "h": float(r["true_h_mm"]), "meas": r.get("meas_mm") or None,
                         "board_target": r.get("board_target_mm") or None, "ref": r.get("ref_mm") or None,
                         "rpm": float(r["rpm"]), "rpm_cmd": float(r["rpm_cmd"]), "state": r.get("board_state", "")})
    return rows


def replay(csv_path: Path) -> None:
    fig, ax_h, ax_n, lines, state_text = _setup(f"M3 HIL · {csv_path.name}")
    _update(_load_csv(csv_path), lines, ax_h, ax_n, state_text, [], None)
    plt.show()


def save_png(csv_path: Path, png_path: Path, title: str) -> None:
    """Draws a saved run into a PNG (used by tests/run_all.py for the report)."""
    fig, ax_h, ax_n, lines, state_text = _setup(title)
    _update(_load_csv(csv_path), lines, ax_h, ax_n, state_text, [], None)
    fig.savefig(png_path, dpi=80)
    plt.close(fig)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    replay(Path(sys.argv[1]))
