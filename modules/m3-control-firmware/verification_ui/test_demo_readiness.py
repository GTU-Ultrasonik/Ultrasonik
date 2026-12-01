"""Regression tests for custom input validation and the software evidence gate."""
import importlib.util
import tempfile
import unittest
from pathlib import Path
from custom import validate, command

spec = importlib.util.spec_from_file_location("runner", Path(__file__).resolve().parents[1] / "tests/run_all.py")
runner = importlib.util.module_from_spec(spec)
spec.loader.exec_module(runner)


class Readiness(unittest.TestCase):
    def test_custom_values(self):
        args = validate("hold", {"noise-mm": "15", "drop": "0.2", "seed": "7"})
        self.assertEqual(args["noise-mm"], 15)
        self.assertEqual(args["drop"], 0.2)
        self.assertEqual(args["seed"], 7)
        argv = command("vboard", "hold", args)
        self.assertIn("--virtual", argv)
        self.assertEqual(argv[argv.index("--noise-mm") + 1], "15.0")

    def test_invalid_inputs(self):
        for values in ({"drop": "nan"}, {"drop": 1.1}, {"seed": 1.5}, {"duration": 1},
                       {"height_timeout_ms": 500}, {"noise-mm": "bad"}):
            with self.subTest(values=values), self.assertRaises(ValueError):
                validate("hold", values)
        with self.assertRaises(ValueError):
            validate("targets", {"target": 850, "amp": 100})
        with self.assertRaises(ValueError):
            validate("camera_loss", {"duration": 20, "fault-at": 18})

    def test_strict_limits(self):
        self.assertTrue(runner.measurement_pass(100, 100, "<="))
        self.assertFalse(runner.measurement_pass(100.1, 100, "<="))
        self.assertFalse(runner.measurement_pass(50, 50, "<"))
        for value in (None, float("nan"), float("inf"), "5", True):
            self.assertFalse(runner.measurement_pass(value, 100, "<="))

    def test_failed_measurement_fails_gate(self):
        good = {}
        for _, scenario, key, limit, _, _ in runner.HIL_CHECKS:
            good.setdefault(scenario, {})[key] = limit / 2
        rows = [("native", "example", True, "")]
        self.assertTrue(runner.software_pass(0, 0, 0, rows, good))
        good["fan_state_lost"]["fault_after_ms"] = 100.1
        self.assertFalse(runner.software_pass(0, 0, 0, rows, good))
        self.assertFalse(runner.software_pass(0, 0, None, rows, {}))

    def test_junit_missing_empty_failure_skipped(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "report.xml"
            self.assertFalse(runner.parse_junit(p, "native")[0][2])
            for xml in ("<testsuite/>", "<bad", "<testsuite><testcase><failure/></testcase></testsuite>",
                        "<testsuite><testcase><skipped/></testcase></testsuite>"):
                p.write_text(xml)
                self.assertFalse(runner.parse_junit(p, "native")[0][2])


if __name__ == "__main__":
    unittest.main()
