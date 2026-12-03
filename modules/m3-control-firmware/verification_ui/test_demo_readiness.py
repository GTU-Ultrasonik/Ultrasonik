"""Regression tests for custom input validation and the software evidence gate."""
import importlib.util
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
from custom import active_fields, validate, command
from verification import check_traces, checks, evidence_rows

spec = importlib.util.spec_from_file_location("runner", Path(__file__).resolve().parents[1] / "tests/run_all.py")
runner = importlib.util.module_from_spec(spec)
spec.loader.exec_module(runner)


class Readiness(unittest.TestCase):
    def test_board_fan_timeout_and_latency_evidence(self):
        hil = Path(__file__).resolve().parents[1] / "standins/hil"
        with patch.object(runner.sys, "path", [str(hil), *runner.sys.path]):
            import run_board_hil as board

        _, _, limits = next(run for run in board.RUNS if run[0] == "fan_state_lost")
        key, op, limit = limits[0]
        self.assertTrue(board.check({key: 100}, key, op, limit))
        for value in (100.04, float("nan"), True):
            self.assertFalse(board.check({key: value}, key, op, limit))
        valid = {"mode": "serial", "simulated_elapsed_s": 600, "net_load_sent": 60000,
                 "board_diag": {"lat_max_us": 5000, "heights_used": 35997,
                                "heights_lost": 0, "lat_over_5ms": 0}}
        self.assertTrue(board.r33_pass(valid))
        self.assertTrue(all(row["result"] == "PASS" for row in checks("r33_latency", valid)))
        for changed in ({"simulated_elapsed_s": 599}, {"net_load_sent": 0},
                        {"board_diag": {**valid["board_diag"], "heights_used": 0}}):
            sample = {**valid, **changed}
            self.assertFalse(board.r33_pass(sample))
            self.assertTrue(any(row["result"] == "FAIL" for row in checks("r33_latency", sample)))

    def test_timing_requires_camera_interruption(self):
        result = {"mode": "virtual", "simulated_elapsed_s": 600,
                  "fan_timing": {"max_interval_ms": 10, "gaps_over_12ms": 0, "sequence_errors": 0,
                                 "crc_errors": 0, "session_changes": 0, "count": 72000}}
        self.assertTrue(any(row["result"] == "NOT RUN" for row in checks("timing", result)))
        self.assertTrue(all(row["requirement"] == "R3.9" for row in checks("hold_bad_data", result)))

    def test_custom_values(self):
        args = validate("hold", {"noise-mm": "15", "drop": "0.2", "seed": "7"})
        self.assertEqual(args["noise-mm"], 15)
        self.assertEqual(args["drop"], 0.2)
        self.assertEqual(args["seed"], 7)
        argv = command("vboard", "hold", args)
        self.assertIn("--virtual", argv)
        self.assertEqual(argv[argv.index("--noise-mm") + 1], "15.0")
        self.assertEqual(argv[argv.index("--config") + 1], str(Path(argv[1]).parents[2] / "config/hil_config.example.json"))
        self.assertNotIn("settle", active_fields("camera_loss"))

    def test_invalid_inputs(self):
        for values in ({"drop": "nan"}, {"drop": 1.1}, {"seed": 1.5}, {"duration": 1},
                       {"height_timeout_ms": 500}, {"noise-mm": "bad"}, {"target": True}):
            with self.subTest(values=values), self.assertRaises(ValueError):
                validate("hold", values)
        with self.assertRaises(ValueError):
            validate("targets", {"target": 850, "amp": 100})
        with self.assertRaises(ValueError):
            validate("camera_loss", {"duration": 20, "fault-at": 18})
        with self.assertRaises(ValueError):
            validate("camera_loss", {"settle": 5})
        for values in ({"settle": 15, "duration": 19}, {"step-from": 500}):
            with self.subTest(values=values), self.assertRaises(ValueError):
                validate("step", values)

    def test_strict_limits(self):
        self.assertTrue(runner.measurement_pass(100, 100, "<="))
        self.assertFalse(runner.measurement_pass(100.1, 100, "<="))
        self.assertFalse(runner.measurement_pass(50, 50, "<"))
        for value in (None, float("nan"), float("inf"), "5", True, -0.1):
            self.assertFalse(runner.measurement_pass(value, 100, "<="))
        self.assertEqual(checks("fan_state_lost", {"off_after_loss_ms": 100.0000001})[0]["result"], "FAIL")
        self.assertEqual(checks("fan_state_lost", {"off_after_loss_ms": True})[0]["result"], "FAIL")
        self.assertEqual(checks("r33_latency", {"board_diag": {"lat_max_us": 1}}), [])

    def test_failed_measurement_fails_gate(self):
        good = {}
        for _, scenario, key, limit, _, _ in runner.HIL_CHECKS:
            good.setdefault(scenario, {})[key] = limit / 2
        for scenario in ("start_and_status", "commands"):
            good[scenario] = {}
        for scenario, result in good.items():
            result.update(mode="virtual", final_state="Run", crc_errors=0,
                          scenario="hold" if scenario in ("hold_bad_data", "start_and_status") else scenario)
        rows = [("native", "example", True, "")]
        self.assertTrue(runner.software_pass(0, 0, 0, rows, good))
        good["step"]["mode"] = "serial"
        self.assertFalse(runner.software_pass(0, 0, 0, rows, good))
        good["step"]["mode"] = "virtual"
        good["fan_state_lost"]["fault_after_ms"] = 100.1
        self.assertFalse(runner.software_pass(0, 0, 0, rows, good))
        self.assertFalse(runner.software_pass(0, 0, None, rows, {}))

    def test_game_scenario_gate_expects_idle_and_its_own_checks(self):
        good = {}
        for _, scenario, key, limit, _, _ in runner.HIL_CHECKS:
            good.setdefault(scenario, {})[key] = limit / 2
        for scenario in ("start_and_status", "commands"):
            good[scenario] = {}
        for scenario, result in good.items():
            result.update(mode="virtual", final_state="Run", crc_errors=0,
                          scenario="hold" if scenario in ("hold_bad_data", "start_and_status") else scenario)
        rows = [("native", "example", True, "")]
        good["game"] = {"mode": "virtual", "scenario": "game", "final_state": "Idle", "crc_errors": 0,
                        "game": {"pass": True}}
        self.assertTrue(runner.software_pass(0, 0, 0, rows, good))
        good["game"]["game"]["pass"] = False                     # a failed game check fails the gate
        self.assertFalse(runner.software_pass(0, 0, 0, rows, good))
        good["game"].update(final_state="Run", game={"pass": True})  # no hit stop: fails
        self.assertFalse(runner.software_pass(0, 0, 0, rows, good))
        good["game"]["final_state"] = "Idle"
        good["hold_bad_data"]["final_state"] = "Idle"            # other scenarios still need Run
        self.assertFalse(runner.software_pass(0, 0, 0, rows, good))

    def test_junit_missing_empty_failure_skipped(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "report.xml"
            self.assertFalse(runner.parse_junit(p, "native")[0][2])
            for xml in ("<testsuite/>", "<bad", "<testsuite><testcase><failure/></testcase></testsuite>",
                        "<testsuite><testcase><skipped/></testcase></testsuite>",
                        '<testsuite tests="2"><testcase name="ok"/></testsuite>',
                        '<testsuite><testcase name="bad" status="FAILED"/></testsuite>'):
                p.write_text(xml)
                self.assertFalse(runner.parse_junit(p, "native")[0][2])

    def test_missing_stale_and_empty_traces(self):
        with tempfile.TemporaryDirectory() as d:
            folder = Path(d)
            with self.assertRaisesRegex(ValueError, "outside this run"):
                check_traces({"log": str(folder.parent / "old.csv")}, folder, 1)
            trace = folder / "trace.csv"
            with self.assertRaises(FileNotFoundError):
                check_traces({"log": str(trace)}, folder, 1)
            trace.write_text("t_s,true_h_mm,board_target_mm,ref_mm,rpm,board_state\n")
            with self.assertRaisesRegex(ValueError, "end of the run"):
                check_traces({"log": str(trace)}, folder, 1)

    def test_incomplete_batch_cannot_display_passes(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "verification.json"
            path.write_text('{"complete":false,"expected_runs":2,"runs":[]}')
            with self.assertRaisesRegex(ValueError, "incomplete"):
                evidence_rows(path)

    def test_main_does_not_read_legacy_evidence(self):
        with tempfile.TemporaryDirectory() as d:
            folder = Path(d)
            (folder / "hil_virtual_testos.json").write_text('{"old": {"mode": "virtual"}}')

            def junit_only(cmd, cwd, env=None):
                path = cmd[-1].removeprefix("--junitxml=")
                Path(path).write_text('<testsuite tests="1"><testcase name="passed"/></testsuite>')
                return 0

            with patch.object(runner, "REPORTS", folder), patch.object(runner, "run", junit_only), \
                    patch.object(runner.platform, "system", return_value="TestOS"), \
                    patch.object(runner.sys, "argv", ["run_all.py", "--no-firmware"]):
                self.assertEqual(runner.main(), 1)
            report = next(folder.glob("report_testos_*.md")).read_text(encoding="utf-8")
            self.assertIn("required virtual HIL evidence missing", report)
            self.assertIn("Software gate: FAIL", report)


if __name__ == "__main__":
    unittest.main()
