"""Scenario descriptions and presentation of Inspector evidence."""
from __future__ import annotations

import math
from pathlib import Path

from custom import FIELDS, active_fields, validate
from verification import checks

SCENARIOS = {
    "hold": ("Hold a target", "Launch and track a fixed target. Evaluate tracking after the measurement start."),
    "step": ("Step response", "Launch, move to the start height, then command the end height. Measure overshoot and time in the ±20 mm band."),
    "targets": ("Network wave", "Play a timestamped M4 stand-in wave. Compare the board target with the sent reference despite injected delay."),
    "commands": ("Command validation", "Accept an in-range gain change. Refuse a safety-limit write, an out-of-range gain and a live mode change."),
    "camera_loss": ("Camera loss", "Stop M2 height frames. Expect a height-timeout Fault and disabled output."),
    "bridged_only": ("Bridged-only heights", "Supply predicted heights without new real frames. Expect the real-height timer to expire."),
    "repeated_frame": ("Repeated camera frame", "Replay a stale camera frame. Expect the real-height timer to expire."),
    "m2_restart": ("M2 restart", "Interrupt heights, then restore them under a new M2 session."),
    "m1_fault": ("M1 fault", "Inject a fault flag from the M1 stand-in. Expect a latched Fault and disabled output."),
    "estop": ("E-stop", "Inject the M1 stand-in E-stop. Expect a latched Fault and disabled output."),
    "fan_state_lost": ("fan_state loss", "Stop M1 fan_state messages. Expect a latched Fault and disabled output."),
}
FAULTS = tuple(SCENARIOS)[4:]
RECOVERY = "The rig clears the cause after 1 s. Reset/Start is requested after 2 s."
PRESETS = {
    "Normal hold": ("hold", {"noise-mm": 1, "drop": 0}),
    "Official step inputs (exploratory replay)": ("step", {"duration": 30, "noise-mm": 1, "drop": 0, "seed": 13}),
    "Noisy measurements": ("hold", {"noise-mm": 15, "drop": 0.20, "seed": 7}),
    "Model uncertainty (+30%)": ("hold", {"model-scale": 1.3}),
    "Network delay (150 ms)": ("targets", {"duration": 40, "noise-mm": 1, "drop": 0, "seed": 10}),
    "Camera loss": ("camera_loss", {"duration": 16, "noise-mm": 1, "drop": 0, "seed": 12}),
    "fan_state loss": ("fan_state_lost", {"duration": 16, "noise-mm": 1, "drop": 0, "seed": 12}),
}
PURPOSE = {
    "target": "Reference height sent to the controller.",
    "duration": "Time driven on the simulator clock.",
    "settle": "Start the measurement window at this time.",
    "noise-mm": "Standard deviation of added camera noise.",
    "drop": "Chance of dropping a camera frame. 0.05 = 5%.",
    "model-scale": "Scale the plant model. 1 = nominal, 1.3 = +30%.",
    "seed": "Repeat the same randomized inputs with an integer seed.",
    "step-from": "Hold here before the measured step.",
    "step-to": "Final commanded height.",
    "move-at": "Time to change from launch height to step start.",
    "amp": "Peak deviation from the centre. Keep the wave within 100–900 mm.",
    "freq": "Number of wave cycles per second.",
    "max-delay": "Maximum uniform random delay. 0.150 s = 150 ms.",
    "fault-at": "Inject the selected fault at this simulator time.",
}
METRICS = {
    "final_state": ("Final board state", ""),
    "simulated_elapsed_s": ("Simulated elapsed time", "s"),
    "mean_err_mm": ("Mean absolute tracking error", "mm"),
    "p2p_mm": ("Peak-to-peak height", "mm"),
    "overshoot_mm": ("Step overshoot", "mm"),
    "settle_s": ("Step settling time", "s"),
    "target_err_max_mm": ("Maximum played-target error", "mm"),
    "fault_injected_s": ("Fault injection", "s"),
    "output_disabled_s": ("Output disabled", "s"),
    "off_after_loss_ms": ("Injection to output disable", "ms"),
    "fault_after_ms": ("Injection to Fault", "ms"),
    "last_real_to_disable_ms": ("Last real height to disable", "ms"),
    "last_fan_state_to_disable_ms": ("Last fan_state to disable", "ms"),
    "fault_cause": ("Reported fault reason", ""),
    "pre_fault_running": ("Running before injection", ""),
    "disabled_command_zero": ("Zero RPM while disabled", ""),
    "in_fault_until_reset": ("Fault held until Reset", ""),
    "unexpected_reenable": ("Unexpected re-enable", ""),
    "restarted_at_s": ("Start ACK after recovery", "s"),
    "fan_cmds": ("Accepted fan_cmd frames", ""),
    "crc_errors": ("CRC errors", ""),
    "max_interval_ms": ("Maximum fan_cmd interval", "ms"),
    "sequence_errors": ("fan_cmd sequence errors", ""),
}


def field_detail(scenario, key):
    label, _, low, high = FIELDS[key]
    purpose = PURPOSE[key]
    if key == "target":
        label = {"step": "Launch height (mm)", "targets": "Wave centre (mm)"}.get(scenario, "Target height (mm)")
    if key == "settle":
        if scenario == "step":
            label, purpose = "Step time (s)", "Command the end height. Leave more than 4 s after this change."
        elif scenario == "commands":
            label, purpose = "First command (s)", "Start the SET test and measurement window. Leave more than 2 s."
        else:
            label = "Measurement start (s)"
            if scenario == "targets":
                purpose += " The wave starts 5 s earlier, at the earliest at 0 s."
    return label, f"{low:g}–{high:g}", purpose


def preset(name):
    scenario, overrides = PRESETS[name]
    return scenario, validate(scenario, overrides)


def expectation(scenario):
    if scenario == "manual":
        return "Read live board status and actual ACKs. Clear an injected fault, then send Reset and Start."
    text = SCENARIOS.get(scenario, ("", ""))[1]
    return f"{text} {RECOVERY}" if scenario in FAULTS else text


def entry_scenario(name, inputs):
    return {key: inputs.get(key, FIELDS[key][1]) for key in active_fields(name)}


def evidence_path(line, directory):
    marker = "Evidence: "
    if not line.startswith(marker):
        return None
    path = Path(line[len(marker):].strip())
    if path.is_absolute() and path.suffix == ".json" and path.resolve().is_relative_to(directory.resolve()):
        return path.resolve()
    return None


def evidence_status(data, exit_code=None):
    kind = data.get("kind")
    if kind == "live" or kind == "custom exploration (not acceptance)":
        return "FAILED EXECUTION" if data.get("execution") == "failed" or exit_code not in (0, None) else (
            "EXPLORATORY" if str(data.get("execution", "")).startswith("completed") else "NOT RUN")
    if kind == "software":
        if data.get("complete") is not True:
            return "NOT RUN"
        verdict = data.get("verdict")
        return "FAIL" if exit_code not in (0, None) else verdict if verdict in ("PASS", "FAIL") else "NOT RUN"
    if kind in ("safety", "performance"):
        runs = data.get("runs", [])
        if data.get("complete") is not True or not runs or data.get("expected_runs") != len(runs):
            return "NOT RUN"
        return "PASS" if exit_code in (0, None) and all(
            run.get("checks") and all(check.get("result") == "PASS" for check in run["checks"])
            for run in runs
        ) else "FAIL"
    return "SAVED EVIDENCE"


def display(value, unit=""):
    if value is None or (type(value) is float and not math.isfinite(value)):
        return "NOT RUN"
    if isinstance(value, bool):
        return "Yes" if value else "No"
    if isinstance(value, float):
        value = f"{value:.7g}"
    return f"{value} {unit}".strip()


def artifact_paths(path, data, result):
    candidates = [("Run JSON", path), ("Markdown report", data.get("report")),
                  ("Height / RPM trace (CSV)", result.get("log")),
                  ("fan_cmd timing (CSV)", result.get("fan_timing_log")),
                  ("Saved plot (PNG)", data.get("plot"))]
    candidates.extend((Path(value).name, value) for value in data.get("artifacts", []))
    return [(label, Path(value)) for label, value in candidates if value]


def inspect_report(path, data, case=None):
    result = case.get("result", {}) if case is not None else data.get("measurements", {})
    scenario = result.get("scenario") or data.get("scenario", "")
    inputs = result.get("inputs", {}) if case is not None else data.get("inputs", {})
    if case is not None and not inputs and case.get("seed") is not None:
        inputs = {"seed": case["seed"]}
    kind = data.get("kind")
    tree = data.get("working_tree_dirty")
    if "working_tree" in data and data["working_tree"] != "unknown":
        tree = bool(data["working_tree"])
    lines = [
        ("Run", SCENARIOS.get(scenario, (case["name"] if case is not None else kind or "Report", ""))[0]),
        ("Source", data.get("source") or "Unidentified"),
        ("Commit", data.get("commit") or "Unavailable"),
        ("Working tree", "Unknown" if tree is None else "Modified" if tree else "Clean"),
        ("Execution time", display(data.get("execution_seconds"), "s")),
    ]
    if case is not None:
        lines.append(("Scenario execution", display(result.get("execution_seconds"), "s")))
    if "execution" in data:
        lines.append(("Execution", "Completed" if data["execution"].startswith("completed") else "Failed"))
    if data.get("error"):
        lines.append(("Error", data["error"]))
    if kind == "software":
        lines.append(("Expected", "Build if selected, run native and Python suites, and record all required virtual measurements."))
    elif kind in ("performance", "safety"):
        lines.append(("Fixed suite", f"{len(data.get('runs', []))}/{data.get('expected_runs', '?')} cases saved"))
    if expectation(scenario):
        lines.append(("Expected", expectation(scenario)))
    for key, value in inputs.items():
        label = field_detail(scenario, key)[0] if key in FIELDS else key
        lines.append((label, display(value)))

    reference = kind == "custom exploration (not acceptance)"
    records = case.get("checks", []) if case is not None else []
    if reference:
        records = checks("hold_500" if scenario == "hold" else scenario, result)
    metrics = {"final_state", "simulated_elapsed_s", "fan_cmds", "crc_errors"}
    metrics.update(c["metric"] for c in records)
    if scenario in FAULTS:
        metrics.update(("fault_injected_s", "output_disabled_s", "restarted_at_s", "pre_fault_running"))
    if scenario == "targets":
        metrics.add("mean_err_mm")
    values = {**result, **(result.get("fan_timing") or {})}
    measurements = [(label, display(values.get(key), unit))
                    for key, (label, unit) in METRICS.items() if key in metrics and scenario]
    if not scenario and case is None and result:
        measurements.extend((key, display(value)) for key, value in result.items())
    criteria = []
    for check in records:
        metric = check["metric"]
        label, unit = METRICS.get(metric, (check.get("caption") or metric, ""))
        value = display(check.get("value"), unit)
        criterion = "Reference" if reference else check.get("result", "NOT RUN")
        criteria.append((label, value, f"{check['limit']} {unit}".strip(), criterion))
    if scenario in ("commands", "manual"):
        for ack in result.get("acks", []):
            name = f"{ack.get('cmd', '?')} {ack.get('param') or ''}".strip()
            value = f"applied {display(ack.get('applied'))}" if ack.get("param") else ""
            decision = "Accepted" if ack.get("ok") is True else "Refused" if ack.get("ok") is False else "Unconfirmed"
            measurements.append((f"ACK {ack.get('request_id', '?')} · {name}",
                                 " · ".join(part for part in (decision, value, ack.get("reason")) if part)))
    return lines, measurements, criteria, artifact_paths(path, data, result)
