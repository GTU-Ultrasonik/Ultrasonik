"""Nonvisual regression tests for the laboratory and run inspector."""
import json
import math
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import custom
import graphs
import laboratory as lab
from verification import evidence_rows


class Laboratory(unittest.TestCase):
    def test_presets_use_real_simulator_inputs(self):
        for name in lab.PRESETS:
            with self.subTest(name=name):
                scenario, values = lab.preset(name)
                self.assertEqual(values, custom.validate(scenario, values))
                self.assertEqual(tuple(values), tuple(custom.active_fields(scenario)))
        scenario, step = lab.preset("Official step inputs (exploratory replay)")
        self.assertEqual((scenario, step["step-from"], step["step-to"], step["settle"], step["seed"]),
                         ("step", 300, 500, 15, 13))
        self.assertNotIn("settle", custom.active_fields("camera_loss"))
        self.assertIn("0.05 = 5%", lab.field_detail("hold", "drop")[2])

    def test_run_identity_requires_the_emitted_path(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            result = root / "new.json"
            self.assertEqual(lab.evidence_path(f"Evidence: {result}\n", root), result.resolve())
            for line in ("report: old.json", "Evidence: relative.json", f"Evidence: {root.parent / 'outside.json'}"):
                self.assertIsNone(lab.evidence_path(line, root))

    def test_run_status_separates_acceptance_from_execution(self):
        custom_record = {"kind": "custom exploration (not acceptance)", "execution": "completed"}
        self.assertEqual(lab.evidence_status(custom_record, 0), "EXPLORATORY")
        self.assertEqual(lab.evidence_status(custom_record, 1), "FAILED EXECUTION")
        safety = {"kind": "safety", "complete": True, "runs": [{"checks": [{"result": "PASS"}]}], "expected_runs": 2}
        self.assertEqual(lab.evidence_status(safety), "NOT RUN")
        safety["expected_runs"] = 1
        self.assertEqual(lab.evidence_status(safety), "PASS")
        safety["runs"][0]["checks"][0]["result"] = "NOT RUN"
        self.assertEqual(lab.evidence_status(safety), "FAIL")

    def test_missing_measurements_do_not_become_zero_or_pass(self):
        data = {"kind": "custom exploration (not acceptance)", "scenario": "step",
                "measurements": {"settle_s": None, "overshoot_mm": 0}, "execution": "completed"}
        _, values, criteria, _ = lab.inspect_report(Path("step.json"), data)
        self.assertEqual(dict(values)["Step settling time"], "NOT RUN")
        self.assertEqual(dict(values)["Step overshoot"], "0 mm")
        self.assertTrue(all(row[-1] == "Reference" for row in criteria))
        self.assertFalse(any(row[-1] == "PASS" for row in criteria))

    def test_software_manifest_is_a_requirement_source(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "report.json"
            path.write_text(json.dumps({"kind": "software", "complete": True, "runs": [
                {"name": "step", "checks": [{"requirement": "R3.8", "result": "FAIL"}]},
            ]}), encoding="utf-8")
            self.assertEqual(evidence_rows(path), [("step", {"requirement": "R3.8", "result": "FAIL"})])

    def test_tracking_plot_uses_real_samples_and_preserves_gaps(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "trace.csv"
            path.write_text("t_s,true_h_mm,ref_mm,board_state\n0.01,410,400,Run\n0.02,,400,Fault\n",
                            encoding="utf-8")
            rows = graphs.read_trace(path)
            error = graphs.tracking_error(rows)
            self.assertEqual(error[0], 10)
            self.assertTrue(math.isnan(error[1]))
            figure = graphs.trajectory(path, "Virtual board", {
                "scenario": "camera_loss", "fault_injected_s": .012, "output_disabled_s": .017,
            })
            self.assertEqual(len(figure.axes), 4)
            labels = [text.get_text() for text in figure.axes[-1].get_legend().get_texts()]
            self.assertEqual(labels, ["Fault injected 0.012 s", "Output disabled 0.017 s"])

    def test_simulator_failure_saves_evidence_without_measurements(self):
        with tempfile.TemporaryDirectory() as d:
            folder = Path(d)
            with patch.object(custom, "OUT", folder), patch.object(custom.subprocess, "check_output", return_value=""), \
                    patch.object(custom.subprocess, "run", side_effect=FileNotFoundError("missing binary")):
                self.assertEqual(custom.run("missing", "hold", {}), 1)
            path = next(folder.glob("*.json"))
            data = json.loads(path.read_text(encoding="utf-8"))
            self.assertEqual(data["execution"], "failed")
            self.assertEqual(data["error"], "missing binary")
            self.assertNotIn("measurements", data)
            self.assertTrue(path.with_suffix(".md").is_file())


if __name__ == "__main__":
    unittest.main()
