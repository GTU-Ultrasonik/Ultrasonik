"""Unit tests of the test report: how results are combined and what the report shows."""

from __future__ import annotations

import json

from ultrasonik_m4.report import (
    FAIL,
    NOT_RUN,
    PASS,
    PENDING,
    REQUIREMENTS,
    UNDECIDED,
    ReportInput,
    Step,
    headline,
    load_results,
    overall_passed,
    render_markdown,
    requirement_status,
    summarise,
    write_report,
)

BY_ID = {requirement.id: requirement for requirement in REQUIREMENTS}


def check(requirement: str, passed: bool | None, plot: str | None = None) -> dict:
    return {
        "requirement": requirement,
        "check": f"check of {requirement}",
        "condition": "a | b",
        "measured": "1.0 mm",
        "passed": passed,
        "note": "",
        "plot": plot,
    }


def all_passing() -> list[dict]:
    """A complete run: every stand-alone check passed, the rig check of R4.6 still open."""
    results = [check(r.id, True) for r in REQUIREMENTS if r.level != "R"]
    return results + [check("R4.6", None)]


def data(results: list[dict], steps: list[Step] | None = None) -> ReportInput:
    return ReportInput(
        system={"Operating system": "Test OS"},
        profile="quick",
        steps=steps if steps is not None else [Step("pytest", True, "ok", 3.0)],
        results=results,
    )


def test_the_thirteen_requirements_of_the_documentation_are_listed():
    ids = [requirement.id for requirement in REQUIREMENTS]
    assert ids[:13] == [f"R4.{number}" for number in range(1, 14)]
    assert [requirement.id for requirement in REQUIREMENTS if requirement.level == "R"] == ["R4.6"]


def test_status_of_one_requirement():
    standalone = BY_ID["R4.1"]
    rig = BY_ID["R4.6"]
    assert requirement_status(standalone, []) == NOT_RUN
    assert requirement_status(standalone, [check("R4.1", True)]) == PASS
    assert requirement_status(standalone, [check("R4.1", True), check("R4.1", False)]) == FAIL
    assert requirement_status(standalone, [check("R4.1", True), check("R4.1", None)]) == UNDECIDED
    assert requirement_status(rig, [check("R4.6", None), check("R4.6", True)]) == PENDING
    assert requirement_status(rig, [check("R4.6", None), check("R4.6", False)]) == FAIL


def test_a_run_passes_with_a_pending_rig_test_and_an_undecided_check():
    results = all_passing() + [check("R4.6", True), check("R4.11", None)]
    report = data(results)
    assert overall_passed(report)
    statuses = {entry["id"]: entry["result"] for entry in summarise(report)}
    assert statuses["R4.6"] == PENDING
    assert statuses["R4.11"] == UNDECIDED
    assert "waiting for the rig: R4.6" in headline(report)
    assert "undecided: R4.11" in headline(report)


def test_a_failed_check_a_missing_requirement_or_a_failed_step_fails_the_run():
    assert not overall_passed(data(all_passing() + [check("R4.3", False)]))
    assert not overall_passed(
        data([item for item in all_passing() if item["requirement"] != "R4.9"])
    )
    assert not overall_passed(data(all_passing(), steps=[Step("ruff check", False, "2 findings")]))
    assert overall_passed(data(all_passing(), steps=[Step("browser tests", None, "skipped")]))


def test_only_the_expected_requirements_are_required():
    python_only = [
        item
        for item in all_passing()
        if item["requirement"] not in ("R4.10", "R4.11", "R4.12", "7.5")
    ]
    report = ReportInput(
        system={},
        profile="quick",
        steps=[],
        results=python_only,
        expected=tuple(f"R4.{number}" for number in (1, 2, 3, 4, 5, 7, 8, 9, 13)),
    )
    assert overall_passed(report)
    assert {entry["id"] for entry in summarise(report)} >= {"R4.1", "R4.13"}
    assert "R4.10" not in {entry["id"] for entry in summarise(report)}


def test_report_files(tmp_path):
    plots = tmp_path / "work_plots"
    plots.mkdir()
    (plots / "r4_01.png").write_bytes(b"png")
    results = all_passing() + [check("R4.1", True, plot="r4_01.png")]
    report = data(results)
    out = write_report(report, tmp_path / "report", plot_source=plots)

    text = out.read_text(encoding="utf-8")
    assert text.startswith("# Module 4 test report")
    assert "| R4.1 | S |" in text and "**PASS**" in text and "**PENDING**" in text
    assert "a \\| b" in text, "a | inside a cell must not break the table"
    assert "![R4.1](plots/r4_01.png)" in text
    assert (tmp_path / "report" / "plots" / "r4_01.png").read_bytes() == b"png"
    assert b"\r" not in out.read_bytes()

    document = json.loads((tmp_path / "report" / "test_report.json").read_text(encoding="utf-8"))
    assert document["passed"] is True
    assert document["module"] == "M4"
    entry = next(item for item in document["requirements"] if item["id"] == "R4.1")
    assert entry["result"] == PASS and len(entry["checks"]) == 2


def test_markdown_lists_every_check_with_its_note():
    results = all_passing() + [dict(check("R4.11", None), note="software rendering")]
    text = render_markdown(data(results))
    assert "1.0 mm (software rendering)" in text
    assert "**open**" in text


def test_results_files_are_read_line_by_line(tmp_path):
    first = tmp_path / "a.jsonl"
    first.write_text(json.dumps(check("R4.1", True)) + "\n\n", encoding="utf-8")
    second = tmp_path / "b.jsonl"
    second.write_text(json.dumps(check("R4.2", False)) + "\n", encoding="utf-8")
    results = load_results([first, second, tmp_path / "missing.jsonl"])
    assert [item["requirement"] for item in results] == ["R4.1", "R4.2"]
