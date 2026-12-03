"""Plot recorded HIL telemetry. Missing samples are left as gaps."""
from __future__ import annotations

import csv
import math


def numeric(value):
    try:
        value = float(value)
        return value if math.isfinite(value) else None
    except (TypeError, ValueError):
        return None


def read_trace(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        reader = csv.DictReader(stream)
        if "t_s" not in (reader.fieldnames or []):
            raise ValueError("CSV has no time column")
        rows = [(t, row) for row in reader if (t := numeric(row["t_s"])) is not None]
    if not rows:
        raise ValueError("CSV has no recorded samples")
    return rows


def signal(rows, key):
    return [number if (number := numeric(row.get(key))) is not None else math.nan for _, row in rows]


def tracking_error(rows):
    return [height - target for height, target in zip(signal(rows, "true_h_mm"), signal(rows, "ref_mm"))]


def axes_for(title, count):
    from matplotlib.figure import Figure
    figure = Figure(figsize=(8.4, 6.2), layout="constrained")
    figure.suptitle(title, fontsize=12)
    axes = figure.subplots(count, 1, sharex=True)
    for axis in axes:
        axis.grid(alpha=.23)
        axis.margins(x=.015)
    axes[-1].set_xlabel("Trace time (s)")
    return figure, axes


def trajectory(path, source, metadata=None):
    rows = read_trace(path)
    if "true_h_mm" not in rows[0][1]:
        raise ValueError("CSV has no height trace")
    times = [time for time, _ in rows]
    metadata = metadata or {}
    figure, (height, error, rpm, state) = axes_for(f"{source} • trajectory and controller output", 4)
    for axis, curves in (
        (height, (("true_h_mm", "True simulated height", "#1d4ed8"), ("meas_mm", "Last M2 stand-in filtered height", "#b45309"),
                  ("ref_mm", "Sent target (reference)", "#64748b"), ("board_target_mm", "Played target (board status)", "#047857"))),
        (rpm, (("requested_rpm", "M3 requested (fan_cmd)", "#b91c1c"), ("rpm_cmd", "M1 stand-in applied target", "#b45309"),
               ("rpm", "Plant simulated speed", "#047857"))),
    ):
        for key, label, color in curves:
            data = signal(rows, key)
            if any(math.isfinite(value) for value in data):
                axis.plot(times, data, color=color, lw=1, label=label)
        if axis.lines:
            axis.legend(loc="upper right", ncols=2, fontsize=8)
    height.set_ylabel("Height (mm)")
    error.set_ylabel("Error (mm)")
    error.plot(times, tracking_error(rows), color="#7c3aed", lw=1, label="True height − sent target")
    if metadata.get("scenario") == "step":
        error.axhspan(-20, 20, color="#bbf7d0", alpha=.5, label="±20 mm step band")
    error.legend(loc="upper right", ncols=2, fontsize=8)
    rpm.set_ylabel("Speed (rpm)")
    states = list(dict.fromkeys(row["board_state"] for _, row in rows if row.get("board_state")))
    if states:
        state.step(times, [states.index(row["board_state"]) if row.get("board_state") else math.nan
                           for _, row in rows], where="post", color="#0e7490")
        state.set_yticks(range(len(states)), states)
    state.set_ylabel("Board state")
    events = [("Fault injected", metadata.get("fault_injected_s"), "#c2410c"),
              ("Output disabled", metadata.get("output_disabled_s"), "#b91c1c")]
    if metadata.get("scenario") == "step":
        events.append(("Step", (metadata.get("inputs") or {}).get("settle"), "#0369a1"))
    for label, raw_time, color in events:
        time = numeric(raw_time)
        if time is not None and times[0] <= time <= times[-1]:
            for axis in (height, error, rpm, state):
                axis.axvline(time, color=color, linestyle="--", lw=1)
            state.plot([], [], color=color, linestyle="--", label=f"{label} {time:g} s")
    if state.get_legend_handles_labels()[0]:
        state.legend(loc="upper right", fontsize=8)
    return figure


def timing(path, source):
    rows = read_trace(path)
    if "interval_ms" not in rows[0][1]:
        raise ValueError("CSV has no fan_cmd intervals")
    times = [time for time, _ in rows]
    intervals, sequence = signal(rows, "interval_ms"), signal(rows, "seq_delta")
    if not any(math.isfinite(value) for value in intervals):
        raise ValueError("No recorded fan_cmd interval samples")
    figure, (interval, seq) = axes_for(f"{source} • fan_cmd trace", 2)
    interval.plot(times, intervals, color="#1d4ed8", lw=.8, label="Observed interval")
    if "Virtual" in source or "virtual" in source:
        interval.axhline(12, color="#b91c1c", linestyle="--", label="12 ms virtual verification limit")
    interval.set_ylabel("Interval (ms)")
    interval.legend(fontsize=8)
    seq.plot(times, sequence, color="#0e7490", lw=.8, label="Observed sequence delta")
    seq.axhline(1, color="#64748b", linestyle="--", label="Expected increment +1")
    violations = [(x, y) for x, y in zip(times, sequence) if math.isfinite(y) and y != 1]
    if violations:
        x, y = zip(*violations)
        seq.scatter(x, y, color="#b91c1c", s=18, label="Sequence discrepancy")
    seq.set_ylabel("Sequence delta")
    seq.legend(fontsize=8)
    return figure


def suite(data):
    from matplotlib.figure import Figure
    figure = Figure(figsize=(8, 5.8), layout="constrained")
    results = data["runs"]
    if data["kind"] == "safety":
        axis = figure.add_subplot()
        figure.suptitle("Virtual safety • worst recorded output-disable time")
        grouped = {}
        limits = {}
        for run in results:
            name = run["name"]
            key = "off_after_loss_ms"
            if name in ("camera_loss", "bridged_only", "repeated_frame", "m2_restart"):
                key = "last_real_to_disable_ms"
            elif name == "fan_state_lost":
                key = "last_fan_state_to_disable_ms"
            for check in run["checks"]:
                if check["metric"] == key and (value := numeric(check["value"])) is not None:
                    grouped.setdefault(name, []).append(value)
                    limits[name] = numeric(check["limit"].split()[-1])
        names = list(grouped)
        add_comparison(axis, names, [max(grouped[name]) for name in names], [limits[name] for name in names], "Disable latency (ms)")
    else:
        figure.suptitle("Virtual performance • recorded measurements")
        names_and_units = (("mean_err_mm", "Mean error (mm)"), ("p2p_mm", "Peak-to-peak (mm)"),
                           ("overshoot_mm", "Step overshoot (mm)"), ("settle_s", "Step settling (s)"))
        for axis, (key, label) in zip(figure.subplots(2, 2).flat, names_and_units):
            points = [(run["name"], value, numeric(check["limit"].split()[-1]))
                      for run in results for check in run["checks"]
                      if check["metric"] == key and (value := numeric(check["value"])) is not None]
            names, values, limits = zip(*points) if points else ([], [], [])
            add_comparison(axis, names, values, limits, label)
    return figure


def add_comparison(axis, names, measured, limits, label):
    if names:
        ticks = list(range(len(names)))
        axis.bar(ticks, measured, color="#2563ad", label="Recorded")
        axis.scatter(ticks, limits, color="#b91c1c", marker="_", s=150, label="Fixed limit")
        axis.set_xticks(ticks, (name.replace("_", " ") for name in names), rotation=26, ha="right", fontsize=8)
        axis.legend(fontsize=8)
    else:
        axis.text(.5, .5, "No measurement", transform=axis.transAxes, ha="center")
    axis.set_ylabel(label)
    axis.grid(axis="y", alpha=.22)
