# SPDX-License-Identifier: GPL-3.0-or-later
"""How stored runs are read, judged, summarised and scored."""

import json
import sys
import tomllib
from collections.abc import Callable
from dataclasses import replace
from pathlib import Path
from typing import Any

import pytest

from harness import results as results_module
from harness import score
from harness.driver import jobs, load_configurations
from harness.manifest import BENCHMARKS, Problem, load_manifest
from harness.results import Results, Run, solve_seconds
from harness.score import Scorer, broken_rules

ACCEPTANCE = tomllib.loads((BENCHMARKS / "acceptance.toml").read_text())
LIMITS = tomllib.loads((BENCHMARKS / "limits.toml").read_text())
ITEMS = {item["measure"]: item for item in ACCEPTANCE["item"] if "measure" in item}
PHASES = {"import_planner": 0.1, "parse": 0.1, "engine_setup": 0.1, "solve": 0.7}
SOLVED = ("SOLVED_SATISFICING",)


def problem(name: str, suite: str = "problems", solvable: bool = True, expected: tuple[str, ...] = SOLVED) -> Problem:
    return Problem(name, suite, "family", (), solvable, False, expected, True)


SOLVABLE = problem("doors13")
UNSOLVABLE = problem("stuck", "reliability", False, ("UNSOLVABLE_INCOMPLETELY",))
REJECTED = problem("numbers", "probes", True, ("UNSUPPORTED_PROBLEM",))

VALID = Run(
    configuration="cpor",
    problem=SOLVABLE,
    also_expected=(),
    seed=0,
    status="SOLVED_SATISFICING",
    set_by="planner",
    error=None,
    returncode=0,
    phases=PHASES,
    metrics={"grounding_seconds": "0.1"},
    declared_supported=True,
    peak_rss_mb=512.0,
    output_stream_bytes=0,
    plan_nodes=3,
    plan_digest="x",
    verdict="valid",
    verdict_reason="",
)
INVALID = replace(VALID, verdict="invalid", verdict_reason="at node 1, the precondition p can be false")
ENDED = replace(VALID, plan_nodes=None, plan_digest=None, verdict=None)
GAVE_UP = replace(ENDED, status="UNSOLVABLE_INCOMPLETELY")
PROVEN = replace(ENDED, status="UNSOLVABLE_PROVEN")
KILLED = replace(ENDED, status="TIMEOUT", set_by="harness", returncode=-9, phases={})
OWN_TIMEOUT = replace(ENDED, status="TIMEOUT")
SIGNAL = replace(KILLED, status="CRASH", returncode=-11)
RAISED = replace(ENDED, status="EXCEPTION", set_by="harness", error="MemoryError: ")


def collect(*runs: Run) -> Results:
    groups: dict[tuple[str, str], list[Run]] = {}
    for run in runs:
        groups.setdefault((run.configuration, run.problem.name), []).append(run)
    return Results({run.problem.name: run.problem for run in runs}, groups)


def test_judgement_of_a_run() -> None:
    def judge(run: Run) -> str:
        names = ("solved", "wrong", "killed", "crashed", "undecided", "as_expected")
        return " ".join(name for name in names if getattr(run, name))

    assert judge(VALID) == "solved as_expected"
    assert judge(INVALID) == "wrong"
    assert judge(replace(VALID, verdict="inconclusive")) == judge(replace(VALID, verdict=None)) == "undecided"
    assert judge(ENDED) == judge(GAVE_UP) == judge(OWN_TIMEOUT) == ""
    assert judge(replace(OWN_TIMEOUT, also_expected=("TIMEOUT",))) == "as_expected"
    assert judge(PROVEN) == "wrong"
    assert judge(replace(GAVE_UP, problem=UNSOLVABLE)) == "solved as_expected"
    assert judge(replace(PROVEN, problem=UNSOLVABLE)) == "solved"
    assert judge(KILLED) == "killed"
    assert judge(SIGNAL) == judge(RAISED) == judge(replace(ENDED, status="INTERNAL_ERROR")) == "crashed"
    assert judge(replace(VALID, returncode=-11)) == "solved crashed"


def configured(role: str, *runs: Run) -> list[Run]:
    names = ACCEPTANCE["configurations"][role]
    return [replace(run, configuration=name) for name in ([names] if isinstance(names, str) else names) for run in runs]


def on(name: str, run: Run, suite: str = "problems", **changes: Any) -> Run:
    return replace(run, problem=problem(name, suite), **changes)


def slowed(run: Run, seconds: float) -> Run:
    return replace(run, phases=PHASES | {"solve": seconds})


@pytest.mark.parametrize(
    ("measure", "runs", "points"),
    [
        ("wrong_answers", [], None),
        ("wrong_answers", [VALID, KILLED], 12),
        ("wrong_answers", [INVALID, VALID], 9),
        ("wrong_answers", [INVALID, replace(PROVEN, problem=UNSOLVABLE)], 6),
        ("wrong_answers", [on(f"p{i}", INVALID) for i in range(6)], 0),
        ("wrong_answers", [INVALID, replace(VALID, verdict="inconclusive")], None),
        ("crashes", [VALID, KILLED], 2),
        ("crashes", [SIGNAL, RAISED], 1),
        ("crashes", [VALID, *configured("address_space", RAISED)], 2),
        ("failure_evidence", [SIGNAL], None),
        ("unsolvable_problems", [VALID], None),
        ("unsolvable_problems", [replace(GAVE_UP, problem=UNSOLVABLE)], 2),
        ("unsolvable_problems", [replace(r, problem=UNSOLVABLE) for r in (GAVE_UP, OWN_TIMEOUT)], 0),
        ("rejections", [replace(ENDED, problem=REJECTED, status="UNSUPPORTED_PROBLEM")], 1),
        ("rejections", [replace(VALID, problem=REJECTED)], 0),
        ("rejections", [replace(VALID, problem=problem("p", expected=("UNSUPPORTED_PROBLEM", *SOLVED)))], None),
        ("timeouts", [], None),
        ("timeouts", configured("timeouts", VALID), None),
        ("timeouts", configured("timeouts", OWN_TIMEOUT), 2),
        ("timeouts", configured("timeouts", slowed(OWN_TIMEOUT, 11)), 1),
        ("timeouts", configured("timeouts", slowed(VALID, 21)), 0),
        ("timeouts", configured("timeouts", KILLED), 0),
        ("memory_exhaustion", configured("address_space", VALID), None),
        ("memory_exhaustion", configured("address_space", RAISED, replace(ENDED, status="MEMOUT")), 1),
        ("memory_exhaustion", configured("address_space", RAISED, SIGNAL), 0),
        ("memory_exhaustion", configured("address_space", replace(RAISED, returncode=-11)), 0),
        ("memory_exhaustion", configured("address_space", replace(KILLED, status="MEMOUT", returncode=0)), 0),
        ("seed_evidence", [VALID, replace(VALID, plan_digest="y")], None),
        ("nondeterministic_plans", [VALID], None),
        ("nondeterministic_plans", [VALID, *configured("repeated", VALID)], 2),
        ("nondeterministic_plans", [VALID, *configured("repeated", replace(VALID, plan_digest="y"))], 1),
        ("nondeterministic_plans", [slowed(VALID, 61), *configured("repeated", replace(VALID, plan_digest="y"))], None),
        ("mixed_validity", [VALID, VALID], 1),
        ("mixed_validity", [VALID, INVALID], 0),
        ("speedup", [VALID], None),
        ("speedup", [VALID, *configured("reference", slowed(VALID, 2.9))], 5),
        ("scaling", [VALID], None),
        ("scaling", [VALID, *configured("reference", VALID)], 2),
        ("scaling", [VALID, *configured("reference", on("doors11", VALID))], 3),
        ("scaling", [VALID, *configured("reference", on("doors15", VALID))], 1),
        ("scaling", [INVALID, *configured("reference", INVALID)], 0),
        ("overhead", [on("blocks2", VALID)], 1),
        ("overhead", [on("blocks2", VALID, metrics={})], None),
        ("peak_memory", [], None),
        ("peak_memory", [VALID, replace(VALID, peak_rss_mb=3000.0)], 1),
        ("peak_memory", [replace(KILLED, status="MEMOUT", peak_rss_mb=25000.0)], 0),
        ("plan_structure", [ENDED], None),
        ("plan_structure", [VALID, INVALID], 2),
        ("plan_structure", [replace(INVALID, verdict_reason="malformed: node 1")], 0),
        ("declared_support", [], None),
        ("declared_support", configured("unchecked", on("a", VALID, "probes"), on("b", INVALID, "probes")), 0),
        (
            "declared_support",
            configured("unchecked", on("a", VALID, "probes"), on("b", KILLED, "probes", declared_supported=False)),
            2,
        ),
        ("declared_support", configured("unchecked", on("a", KILLED, "probes", declared_supported=None)), None),
        ("engine_parameters", [VALID], None),
        (
            "engine_parameters",
            [
                VALID,
                *configured("timeouts", OWN_TIMEOUT),
                *configured("output_stream", replace(VALID, output_stream_bytes=9)),
            ],
            1.5,
        ),
    ],
)
def test_measure(measure: str, runs: list[Run], points: float | None) -> None:
    scorer = Scorer(collect(*runs), ACCEPTANCE["configurations"])
    function: Callable[[dict[str, Any]], tuple[float | None, str]] = getattr(scorer, measure)
    value, evidence = function(ITEMS[measure])
    assert value == points
    assert evidence


@pytest.mark.parametrize(("own", "reference", "points"), [(4, 4, 6), (5, 4, 6 + 2 / 3), (9, 4, 8), (3, 4, 4.5)])
def test_coverage(own: int, reference: int, points: float) -> None:
    runs = [on(f"p{i}", VALID if i < own else GAVE_UP, "probes") for i in range(10)]
    others = [on(f"p{i}", VALID if i < reference else INVALID, "probes") for i in range(10)]
    scorer = Scorer(collect(*runs, *configured("reference", *others)), ACCEPTANCE["configurations"])
    assert scorer.coverage(ITEMS["coverage"] | {"suites": ["conformant"]})[0] is None
    probes = next(item for item in ACCEPTANCE["item"] if item["id"] == "2a")
    assert scorer.coverage(probes)[0] == pytest.approx(points)


def test_rules_on_top_of_the_score() -> None:
    last = LIMITS["rules"]["reference_problem"]

    def rules(*runs: Run) -> list[str]:
        return broken_rules(collect(*runs), ACCEPTANCE["configurations"], LIMITS["rules"])

    assert rules(VALID, *configured("baseline", slowed(VALID, 0.5)), *configured("reference", VALID)) == []
    assert "was not solved" in rules(VALID, KILLED)[0]
    assert "needs 2.9 GB" in rules(replace(VALID, peak_rss_mb=3000.0))[0]
    assert "the baseline 0.40 s" in rules(VALID, *configured("baseline", slowed(VALID, 0.4)))[0]
    unsolvable = replace(GAVE_UP, problem=problem("stuck", solvable=False))
    assert rules(unsolvable, *configured("baseline", slowed(unsolvable, 0.4))) == []
    slow = rules(on(last, VALID), *configured("reference", slowed(on(last, VALID), 0.4)))
    assert ["speedup of 0.57" in slow[0], f"{last} takes 0.70 s" in slow[1]] == [True, True]


def test_acceptance_data_is_complete() -> None:
    assert sum(item["points"] for item in ACCEPTANCE["item"]) == 100
    assert all(callable(getattr(Scorer, measure)) for measure in ITEMS)
    roles = ACCEPTANCE["configurations"]
    named = {name for value in roles.values() for name in ([value] if isinstance(value, str) else value)}
    configurations = load_configurations()
    assert named == configurations.keys()
    assert {suite for c in configurations.values() for suite in c.suites} == LIMITS["run"]["seconds"].keys()
    selected = [name for c in configurations.values() for name in c.problems] + [LIMITS["rules"]["reference_problem"]]
    selected += [name for item in ACCEPTANCE["item"] for name in item.get("problems", ())]
    assert load_manifest().keys() >= set(selected)


def store(folder: Path, seed: int, verdict: str | None, **changes: Any) -> None:
    run: dict[str, Any] = {
        "configuration": "cpor",
        "problem": "small",
        "seed": seed,
        "status": "SOLVED_SATISFICING",
        "set_by": "planner",
        "error": None,
        "returncode": 0,
        "phases": PHASES,
        "plan": [{"action": "a", "parameters": [], "edges": []}],
        "peak_rss_mb": 100.0,
    } | changes
    path = folder / run["configuration"] / run["problem"] / f"seed{seed}"
    path.mkdir(parents=True)
    (path / "run.json").write_text(json.dumps(run))
    if verdict:
        (path / "verdict.json").write_text(json.dumps({"result": verdict, "reason": "", "witness": None}))


MANIFEST = """
[domains.line]
dead_ends = false
[domains.cliff]
dead_ends = true
[[problem]]
name = "small"
suite = "problems"
family = "line"
domain = "d.pddl"
problem = "p.pddl"
solvable = true
expected = ["SOLVED_SATISFICING"]
[[problem]]
name = "built"
suite = "probes"
family = "line"
builder = "module:function"
parses = false
solvable = true
expected = []
[[problem]]
name = "steep"
suite = "extra"
family = "cliff"
builder = "module:function"
solvable = true
expected = ["SOLVED_SATISFICING"]
"""


def test_command_lines(tmp_path: Path, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]) -> None:
    (tmp_path / "manifest.toml").write_text(MANIFEST)
    manifest = load_manifest(tmp_path)
    assert manifest["small"].source == ("--domain", f"{tmp_path}/d.pddl", "--problem", f"{tmp_path}/p.pddl")
    assert manifest["built"].source == ("--builder", "module:function")
    assert [p.guaranteed for p in manifest.values()] == [True, False, False]

    folders = tmp_path / "one", tmp_path / "two"
    store(folders[0], 0, "valid")
    store(folders[1], 1, "invalid", phases=PHASES | {"solve": 0.9})
    results = Results.load(folders, manifest)
    assert [run.verdict for run in results.runs["cpor", "small"]] == ["valid", "invalid"]
    assert solve_seconds(results.runs["cpor", "small"]) == pytest.approx(0.8)

    command = [*map(str, folders), "--benchmarks", str(tmp_path)]
    monkeypatch.setattr(sys, "argv", ["results", *command])
    results_module.main()
    assert "solved with every seed 0/1, wrong 1" in capsys.readouterr().out
    monkeypatch.setattr(sys, "argv", ["results", *command, "--json"])
    results_module.main()
    assert json.loads(capsys.readouterr().out)[0]["verdicts"] == {"valid": 1, "invalid": 1}
    monkeypatch.setattr(sys, "argv", ["results", *command, "--check"])
    with pytest.raises(SystemExit):
        results_module.main()
    capsys.readouterr()
    store(tmp_path / "limited", 0, None, status="TIMEOUT", plan=None, also_expected=["TIMEOUT"])
    expected = [str(folders[0]), str(tmp_path / "limited")]
    monkeypatch.setattr(sys, "argv", ["results", *expected, "--benchmarks", str(tmp_path), "--check"])
    results_module.main()


def test_only_complete_results_are_scored(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]
) -> None:
    (tmp_path / "manifest.toml").write_text(MANIFEST)
    results = tmp_path / "results"
    for job in jobs(load_configurations().values(), load_manifest(tmp_path)):
        store(results, job.seed, "valid", configuration=job.configuration.name, problem=job.problem.name)
    monkeypatch.setattr(sys, "argv", ["score", str(results), "--benchmarks", str(tmp_path)])
    score.main()
    assert "all hold" in capsys.readouterr().out

    run = results / "cpor" / "small" / "seed3"
    (run / "verdict.json").unlink()
    with pytest.raises(SystemExit, match="1"):
        score.main()
    assert "small is solvable and has no dead ends, but was not solved with every seed" in capsys.readouterr().out
    (run / "run.json").unlink()
    with pytest.raises(SystemExit, match=r"runs are missing: 1 of cpor$"):
        score.main()
    assert not capsys.readouterr().out
