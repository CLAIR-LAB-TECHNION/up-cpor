# SPDX-License-Identifier: GPL-3.0-or-later
"""How stored runs are read, judged, summarised and scored."""

import json
import os
import shutil
import subprocess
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
from harness.plan_graph import digest
from harness.results import Results, Run
from harness.score import Scorer, broken_rules

ACCEPTANCE = tomllib.loads((BENCHMARKS / "acceptance.toml").read_text())
LIMITS = tomllib.loads((BENCHMARKS / "limits.toml").read_text())
ITEMS = {item["measure"]: item for item in ACCEPTANCE["item"] if "measure" in item}
PHASES = {"import_unified_planning": 0.4, "import_planner": 0.1, "parse": 0.1, "engine_setup": 0.1, "solve": 0.7}
PHASES |= {"total": 1.5}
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
    planner=None,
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
NO_PLAN = replace(GAVE_UP, problem=problem("localize", "problems", False, ("UNSOLVABLE_INCOMPLETELY",)))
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
    assert judge(replace(VALID, plan_nodes=0, verdict=None)) == "undecided"
    assert judge(ENDED) == judge(GAVE_UP) == judge(OWN_TIMEOUT) == ""
    assert judge(replace(VALID, also_expected=("TIMEOUT",))) == "solved as_expected"
    assert judge(replace(OWN_TIMEOUT, also_expected=("TIMEOUT",))) == "as_expected"
    assert judge(PROVEN) == "wrong"
    assert judge(replace(GAVE_UP, problem=UNSOLVABLE)) == "solved as_expected"
    assert judge(replace(PROVEN, problem=UNSOLVABLE)) == "solved"
    assert judge(replace(VALID, problem=UNSOLVABLE)) == judge(replace(OWN_TIMEOUT, problem=UNSOLVABLE)) == ""
    assert judge(replace(INVALID, problem=UNSOLVABLE)) == "wrong"
    assert judge(KILLED) == judge(replace(KILLED, also_expected=("TIMEOUT",))) == "killed"
    assert judge(replace(KILLED, status="MEMOUT", returncode=None)) == "killed"
    assert judge(replace(INVALID, status="TIMEOUT", also_expected=("TIMEOUT",))) == "wrong"
    assert judge(SIGNAL) == judge(RAISED) == judge(replace(ENDED, status="INTERNAL_ERROR")) == "crashed"
    assert judge(replace(VALID, returncode=-11)) == judge(replace(VALID, returncode=1)) == "solved crashed"
    assert judge(replace(OWN_TIMEOUT, also_expected=("TIMEOUT",), returncode=-11)) == "crashed"


def configured(role: str, *runs: Run) -> list[Run]:
    names = ACCEPTANCE["configurations"][role]
    return [replace(run, configuration=name) for name in ([names] if isinstance(names, str) else names) for run in runs]


def on(name: str, run: Run, suite: str = "problems", **changes: Any) -> Run:
    return replace(run, problem=problem(name, suite), **changes)


def slowed(run: Run, seconds: float) -> Run:
    return replace(run, phases=PHASES | {"solve": seconds})


def seeds(run: Run, *seconds: float) -> list[Run]:
    """One run per time of solve(), each with another seed."""
    return [replace(slowed(run, time), seed=seed) for seed, time in enumerate(seconds)]


@pytest.mark.parametrize(
    ("measure", "runs", "points"),
    [
        ("wrong_answers", [], None),
        ("wrong_answers", [VALID, KILLED], 12),
        ("wrong_answers", [INVALID, replace(INVALID, seed=1), VALID, *configured("repeated", INVALID)], 9),
        ("wrong_answers", [INVALID, replace(PROVEN, problem=UNSOLVABLE)], 6),
        ("wrong_answers", [on(f"p{i}", INVALID) for i in range(6)], 0),
        ("wrong_answers", [INVALID, replace(VALID, verdict="inconclusive")], None),
        ("crashes", [VALID, KILLED], 2),
        ("crashes", [SIGNAL, RAISED, *configured("repeated", SIGNAL)], 1),
        ("crashes", [SIGNAL, on("p", RAISED), on("q", VALID, returncode=-11)], 0),
        ("crashes", [VALID, *configured("address_space", RAISED)], 2),
        ("failure_evidence", [SIGNAL], None),
        ("unsolvable_problems", [VALID], None),
        (
            "unsolvable_problems",
            [
                replace(GAVE_UP, problem=UNSOLVABLE),
                replace(OWN_TIMEOUT, problem=problem("p", "probes", False)),
                replace(OWN_TIMEOUT, problem=problem("q", expected=("UNSOLVABLE_INCOMPLETELY", *SOLVED))),
            ],
            2,
        ),
        ("unsolvable_problems", [replace(r, problem=UNSOLVABLE) for r in (GAVE_UP, OWN_TIMEOUT)], 0),
        ("unsolvable_problems", [replace(GAVE_UP, problem=UNSOLVABLE, returncode=-11)], 0),
        ("rejections", [replace(ENDED, problem=REJECTED, status="UNSUPPORTED_PROBLEM")], 1),
        ("rejections", [replace(VALID, problem=replace(REJECTED, suite="extra"))], 0),
        ("rejections", [replace(VALID, problem=problem("p", expected=("UNSUPPORTED_PROBLEM", *SOLVED)))], None),
        ("timeouts", [], None),
        ("timeouts", configured("timeouts", slowed(VALID, 5)), None),
        ("timeouts", configured("timeouts", slowed(OWN_TIMEOUT, 10), slowed(GAVE_UP, 10)), 2),
        ("timeouts", configured("timeouts", *seeds(OWN_TIMEOUT, 10, 11)), 1),
        ("timeouts", configured("timeouts", slowed(VALID, 6)), 0),
        ("timeouts", configured("timeouts", slowed(INVALID, 1)), 0),
        ("timeouts", configured("timeouts", KILLED), 0),
        ("timeouts", configured("timeouts", replace(OWN_TIMEOUT, status="MEMOUT")), 0),
        ("memory_exhaustion", [], None),
        ("memory_exhaustion", configured("address_space", VALID), None),
        ("memory_exhaustion", configured("address_space", RAISED, replace(ENDED, status="MEMOUT")), 1),
        ("memory_exhaustion", configured("address_space", RAISED, SIGNAL), 0),
        ("memory_exhaustion", configured("address_space", GAVE_UP), 0),
        ("memory_exhaustion", configured("address_space", INVALID), 0),
        ("memory_exhaustion", configured("address_space", replace(RAISED, error="KeyError: 'MemoryError'")), 0),
        ("memory_exhaustion", configured("address_space", replace(RAISED, returncode=-11)), 0),
        ("memory_exhaustion", configured("address_space", replace(KILLED, status="MEMOUT", returncode=0)), 0),
        ("seed_evidence", [VALID, replace(VALID, plan_digest="y")], None),
        ("nondeterministic_plans", [VALID], None),
        ("nondeterministic_plans", configured("repeated", VALID), None),
        ("nondeterministic_plans", [replace(VALID, seed=1), *configured("repeated", VALID)], None),
        ("nondeterministic_plans", [INVALID, *configured("repeated", VALID)], None),
        ("nondeterministic_plans", [VALID, *configured("repeated", VALID)], 2),
        ("nondeterministic_plans", [VALID, *configured("repeated", ENDED)], 1),
        (
            "nondeterministic_plans",
            [
                *seeds(VALID, 59.9, 59.9, 59.9),
                *configured("repeated", *seeds(replace(VALID, plan_digest="y"), 59.9, 59.9, 59.9)),
            ],
            1,
        ),
        ("nondeterministic_plans", [slowed(VALID, 60), *configured("repeated", replace(VALID, plan_digest="y"))], None),
        ("mixed_validity", [VALID, GAVE_UP], 1),
        ("mixed_validity", [on("p", run, "extra") for run in (VALID, INVALID, VALID)], 0),
        ("speedup", [VALID], None),
        ("speedup", [VALID, *configured("reference", INVALID)], None),
        ("speedup", [NO_PLAN, *configured("reference", NO_PLAN)], 2),
        (
            "speedup",
            [
                *seeds(VALID, 10.7, 0.6, 0.7, 5, 0.1),
                *configured("reference", *seeds(VALID, 0.1, 2.9, 90, 2.8, 3)),
                *(on("p", run, "conformant") for run in [VALID, *configured("reference", VALID)]),
            ],
            5,
        ),
        ("scaling", [VALID], None),
        ("scaling", [VALID, *configured("reference", VALID)], 2),
        ("scaling", [VALID, *configured("reference", on("doors11", VALID))], 3),
        ("scaling", [VALID, *configured("reference", on("doors9", VALID))], 3),
        ("scaling", [VALID, *configured("reference", on("doors15", VALID))], 1),
        ("scaling", [on("doors5", VALID), *configured("reference", on("doors5", VALID))], 2),
        ("scaling", [on("doors5", VALID), *configured("reference", on("doors11", VALID))], 0),
        ("scaling", [INVALID, *configured("reference", INVALID)], 0),
        ("overhead", [on("blocks2", VALID), on("blocks3", KILLED, metrics={})], 1),
        ("overhead", [on("blocks2", VALID, metrics={"grounding_seconds": "0.4"})], 0.5),
        ("overhead", [on("blocks2", VALID, metrics={}), on("blocks3", VALID)], None),
        ("peak_memory", [], None),
        ("peak_memory", [VALID, replace(VALID, peak_rss_mb=2048.0), on("p", VALID, "extra", peak_rss_mb=9000.0)], 2),
        ("peak_memory", [VALID, replace(VALID, peak_rss_mb=2049.0)], 1),
        ("peak_memory", [replace(KILLED, status="MEMOUT", peak_rss_mb=25000.0)], 0),
        ("plan_structure", [ENDED], None),
        ("plan_structure", [VALID, INVALID], 2),
        ("plan_structure", [replace(INVALID, verdict_reason="malformed: node 1")], 0),
        ("declared_support", [], None),
        ("declared_support", configured("unchecked", on("a", VALID, "probes"), on("b", INVALID, "probes")), 0),
        ("declared_support", configured("unchecked", on("a", VALID, "probes"), on("a", INVALID, "probes", seed=1)), 0),
        (
            "declared_support",
            configured(
                "unchecked", replace(VALID, problem=REJECTED), on("b", KILLED, "probes", declared_supported=False)
            ),
            2,
        ),
        (
            "declared_support",
            configured(
                "unchecked", INVALID, *(on(name, VALID, "probes") for name in "abc"), on("d", INVALID, "probes")
            ),
            1,
        ),
        (
            "declared_support",
            configured("unchecked", on("a", KILLED, "probes", declared_supported=None), on("b", VALID, "probes")),
            None,
        ),
        ("engine_parameters", [VALID], None),
        ("engine_parameters", [VALID, *configured("timeouts", OWN_TIMEOUT)], None),
        ("engine_parameters", [VALID, *configured("output_stream", VALID)], None),
        (
            "engine_parameters",
            [
                VALID,
                *configured("timeouts", KILLED),
                *configured("output_stream", *(replace(VALID, output_stream_bytes=size) for size in (1, 0, 1))),
            ],
            0,
        ),
        (
            "engine_parameters",
            [
                VALID,
                *configured("timeouts", slowed(OWN_TIMEOUT, 11)),
                *configured("output_stream", replace(VALID, output_stream_bytes=1)),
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


@pytest.mark.parametrize("configuration", load_configurations())
def test_every_run_with_the_support_check_is_judged(configuration: str) -> None:
    good = replace(VALID, configuration=configuration)
    bad = replace(good, seed=1, returncode=-11, verdict="invalid", verdict_reason="malformed: node 1")
    scorer = Scorer(collect(good, bad), ACCEPTANCE["configurations"])
    judged = configuration not in ("cpor-unchecked", "baseline", "csharp")
    expected = dict.fromkeys(("wrong_answers", "failure_evidence", "plan_structure"), judged)
    expected["crashes"] = judged and configuration != "cpor-memory"
    assert {name: "doors13" in getattr(scorer, name)(ITEMS[name])[1] for name in expected} == expected
    scorer = Scorer(collect(on("doors7", INVALID), replace(good, verdict=None)), ACCEPTANCE["configurations"])
    without_verdict = (None, "plans without a verdict: doors13")
    assert scorer.wrong_answers(ITEMS["wrong_answers"]) == (without_verdict if judged else (9, "1 (doors7)"))


def test_points_and_evidence_of_every_measure() -> None:
    ground = {"grounding_seconds": "0.2"}
    runs = [
        *seeds(on("doors5", VALID), 0.2, 0.2),
        on("doors5", slowed(VALID, 0.2), seed=2, plan_digest="y"),
        on("doors7", INVALID, verdict_reason="malformed: node 1"),
        on("doors7", VALID, seed=1, peak_rss_mb=3072.0),
        on(
            "blocks2", VALID, metrics=ground, phases=PHASES | {"import_planner": 0.2, "engine_setup": 0.2, "solve": 1.5}
        ),
        on("medpks010", VALID, metrics=ground),
        on("blocks3", SIGNAL, error="no result"),
        on("unix1", ENDED, status="INTERNAL_ERROR", returncode=1, metrics=ground),
        on("wumpus10", KILLED),
        on("wumpus10", VALID, seed=1),
        *(on("keys", VALID, "extra", seed=seed, plan_digest=digest) for seed, digest in enumerate("xy")),
        replace(GAVE_UP, problem=UNSOLVABLE),
        replace(OWN_TIMEOUT, problem=replace(UNSOLVABLE, name="stuck2")),
        replace(GAVE_UP, problem=replace(UNSOLVABLE, name="stuck2"), seed=1),
        replace(ENDED, problem=REJECTED, status="UNSUPPORTED_PROBLEM"),
        replace(VALID, problem=problem("costs", "probes", True, ("UNSUPPORTED_PROBLEM",))),
        *configured("repeated", on("doors5", VALID), on("blocks2", VALID, plan_digest="z")),
        *configured("reference", on("doors5", slowed(VALID, 3.7)), on("blocks2", slowed(VALID, 3.7))),
        *configured("reference", on("doors7", VALID), on("blocks3", VALID), on("medpks010", INVALID)),
        on("doors13", slowed(OWN_TIMEOUT, 5.1), configuration="cpor-timeout-5"),
        on("doors13", slowed(VALID, 18), configuration="cpor-timeout-20"),
        *configured(
            "address_space", on("wumpus10", RAISED), on("doors13", ENDED, status="MEMOUT"), on("doors5", VALID)
        ),
        *configured("output_stream", on("blocks2", VALID, output_stream_bytes=1)),
        *configured("unchecked", on("a", VALID, "probes"), on("b", VALID, "probes", declared_supported=False)),
    ]
    scorer = Scorer(collect(*runs), ACCEPTANCE["configurations"])
    assert {measure: getattr(scorer, measure)(item) for measure, item in ITEMS.items()} == {
        "wrong_answers": (9, "1 (doors7)"),
        "unsolvable_problems": (1, "2 problems; not as expected: stuck2"),
        "timeouts": (2, "doors13 with 5 s: TIMEOUT after 5.1 s; doors13 with 20 s: SOLVED_SATISFICING after 18.0 s"),
        "memory_exhaustion": (1, "wumpus10: EXCEPTION MemoryError:; doors13: MEMOUT; doors5: SOLVED_SATISFICING"),
        "rejections": (0, "2 problems; not rejected: costs"),
        "crashes": (1, "2 (blocks3, unix1)"),
        "seed_evidence": (None, "plans differ between seeds on: doors5, keys"),
        "nondeterministic_plans": (1, "1 (blocks2)"),
        "mixed_validity": (0, "1 (doors7)"),
        "coverage": (3.75, "3 against 4; lost: blocks3, doors7; gained: medpks010"),
        "speedup": (5, "4 over 2 problems"),
        "scaling": (1, "doors5 against doors7"),
        "overhead": (1, "0.35 s"),
        "peak_memory": (1, "3 GB on doors7"),
        "failure_evidence": (None, "ended in a signal: blocks3; error without a message: unix1"),
        "plan_structure": (0, "malformed: doors7"),
        "declared_support": (0, "0.5 ; not on: b"),
        "engine_parameters": (2, "without effect: none"),
    }
    assert scorer.engine_parameters({"points": 3})[0] == 3


def test_evidence_names_all_problems_in_order() -> None:
    scorer = Scorer(collect(*(on(name, INVALID) for name in "fbdace")), ACCEPTANCE["configurations"])
    assert scorer.wrong_answers(ITEMS["wrong_answers"]) == (0, "6 (a, b, c, d, e, f)")


def test_evidence_of_measures_without_a_result() -> None:
    runs = [
        INVALID,
        *configured("reference", VALID),
        *configured("timeouts", KILLED),
        *configured("unchecked", on("p", KILLED, "probes", declared_supported=None), on("q", VALID, "probes")),
    ]
    scorer = Scorer(collect(*runs), ACCEPTANCE["configurations"])
    killed = "doors13 with 5 s: TIMEOUT after inf s; doors13 with 20 s: TIMEOUT after inf s"
    assert scorer.timeouts(ITEMS["timeouts"]) == (0, killed)
    assert scorer.scaling(ITEMS["scaling"]) == (0, "none against doors13")
    assert scorer.declared_support(ITEMS["declared_support"]) == (None, "ended before the support was known: p")


def test_evidence_of_limits_that_were_not_reached() -> None:
    runs = [*configured("timeouts", VALID), *configured("address_space", VALID)]
    scorer = Scorer(collect(*runs), ACCEPTANCE["configurations"])
    solved = "doors13 with 5 s: SOLVED_SATISFICING after 0.7 s; doors13 with 20 s: SOLVED_SATISFICING after 0.7 s"
    assert scorer.timeouts(ITEMS["timeouts"]) == (None, solved)
    assert scorer.memory_exhaustion(ITEMS["memory_exhaustion"]) == (None, "doors13: SOLVED_SATISFICING")


def test_allowed_delay_of_a_timeout_grows_with_the_limit() -> None:
    configurations = ACCEPTANCE["configurations"] | {"timeouts": {"cpor": 100}}
    for seconds, points in ((120, 2), (121, 1)):
        scorer = Scorer(collect(slowed(OWN_TIMEOUT, seconds)), configurations)
        assert scorer.timeouts(ITEMS["timeouts"])[0] == points


@pytest.mark.parametrize(
    ("own", "reference", "points"), [(4, 4, 6), (0, 0, 6), (5, 4, 6 + 2 / 3), (9, 4, 8), (3, 4, 4.5)]
)
def test_coverage(own: int, reference: int, points: float) -> None:
    runs = [on(f"p{i}", VALID if i < own else GAVE_UP, "probes") for i in range(10)]
    others = [on(f"p{i}", VALID if i >= 10 - reference else INVALID, "probes") for i in range(10)]
    scorer = Scorer(collect(*runs, *configured("reference", *others)), ACCEPTANCE["configurations"])
    assert scorer.coverage(ITEMS["coverage"] | {"suites": ["conformant"]})[0] is None
    probes = next(item for item in ACCEPTANCE["item"] if item["id"] == "2a")
    assert scorer.coverage(probes)[0] == pytest.approx(points)


def test_rules_on_top_of_the_score() -> None:
    last = LIMITS["rules"]["reference_problem"]

    def rules(*runs: Run) -> list[str]:
        return broken_rules(collect(*runs), ACCEPTANCE["configurations"], LIMITS["rules"])

    solved = slowed(VALID, 0.75)
    assert rules(solved, *configured("baseline", slowed(VALID, 0.5)), *configured("reference", solved)) == []
    assert rules(slowed(VALID, 0.3), *configured("baseline", slowed(VALID, 0.1))) == []
    assert "was not solved" in rules(VALID, VALID, KILLED)[0]
    assert rules(replace(VALID, peak_rss_mb=2048.0)) == []
    assert "needs 2.0 GB" in rules(replace(VALID, peak_rss_mb=2049.0))[0]
    assert "the baseline 0.40 s" in rules(VALID, *configured("baseline", slowed(VALID, 0.4)))[0]
    unsolvable = replace(GAVE_UP, problem=problem("stuck", solvable=False))
    assert rules(unsolvable, *configured("baseline", slowed(unsolvable, 0.4))) == []
    slow = on(last, slowed(VALID, 0.4)), on("p", slowed(VALID, 100))
    assert "speedup of 0.57" in rules(on(last, VALID), *configured("reference", slow[0]))[0]
    assert rules(on(last, VALID), on("p", VALID), *configured("reference", *slow)) == [
        f"{last} takes 0.70 s, the reference 0.40 s"
    ]
    own = on(last, slowed(VALID, 1.5)), on("p", slowed(VALID, 0.1)), on("q", VALID)
    others = on(last, slowed(VALID, 1)), on("p", slowed(VALID, 100)), on("q", slowed(VALID, 0.1))
    assert rules(*own, *configured("reference", *others)) == []


RULES = LIMITS["rules"] | {"reference_factor": 1.3}  # another one than that of the baseline


def test_rules_are_for_medians_on_the_benchmark_problems() -> None:
    results = collect(
        *seeds(VALID, 10.7, 0.6, 0.7, 5, 0.1),
        *configured("baseline", slowed(VALID, 0.5)),
        *configured("reference", VALID),
        on("long", slowed(VALID, 14)),
        *configured("baseline", on("long", slowed(VALID, 10))),
        replace(GAVE_UP, problem=replace(SOLVABLE, name="cliff", dead_ends=True)),
        on("p", VALID, "extra", peak_rss_mb=9000.0),
        *configured("baseline", on("p", slowed(VALID, 0.1), "extra")),
        *configured("reference", on("p", slowed(VALID, 0.1), "extra")),
    )
    assert broken_rules(results, ACCEPTANCE["configurations"], RULES) == []


def test_every_broken_rule_is_named() -> None:
    last = on(LIMITS["rules"]["reference_problem"], VALID)
    a, b, c = (on(name, VALID) for name in "abc")
    results = collect(
        *seeds(a, 0.7, 0.1, 0.7, 0.8, 0.1),
        *configured("baseline", *seeds(a, 0.4, 0.1, 90, 0.5, 0.1)),
        *configured("reference", slowed(a, 0.07)),
        slowed(b, 1),
        *configured("baseline", slowed(b, 0.5)),
        replace(c, peak_rss_mb=2049.0),
        replace(c, seed=1),
        on("d", KILLED, status="MEMOUT", peak_rss_mb=25000.0),
        on("e", GAVE_UP, "probes"),
        NO_PLAN,
        *configured("reference", slowed(NO_PLAN, 2.1)),
        slowed(last, 1.4),
        *configured("reference", slowed(last, 1)),
    )
    assert broken_rules(results, ACCEPTANCE["configurations"], RULES) == [
        "d is solvable and has no dead ends, but was not solved with every seed",
        "e is solvable and has no dead ends, but was not solved with every seed",
        "c needs 2.0 GB",
        "d needs 24.4 GB",
        "a takes 0.70 s, the baseline 0.40 s",
        "b takes 1.00 s, the baseline 0.50 s",
        "solve() has a geometric mean speedup of 0.60 over the reference",
        f"{last.problem.name} takes 1.40 s, the reference 1.00 s",
    ]


def test_rules_compare_only_problems_that_both_solve() -> None:
    last = on(LIMITS["rules"]["reference_problem"], VALID)
    fast_but_wrong = replace(slowed(last, 0.1), verdict="invalid")
    results = collect(last, *configured("baseline", fast_but_wrong), *configured("reference", fast_but_wrong))
    assert broken_rules(results, ACCEPTANCE["configurations"], LIMITS["rules"]) == []


def test_runs_of_different_versions_of_a_planner_do_not_go_together() -> None:
    def mixed(*runs: Run) -> list[str]:
        return score.mixed_planners(collect(VALID, *runs), ACCEPTANCE["configurations"])

    new, old = replace(VALID, planner="new"), replace(VALID, planner="old", seed=1)
    assert mixed(new, *configured("baseline", old), *configured("reference", replace(old, planner="older"))) == []
    assert mixed(new, replace(old, configuration="another")) == []
    assert mixed(*configured("baseline", new, old), *configured("reference", new, old)) == ["baseline", "csharp"]
    for name in load_configurations().keys() - {"baseline", "csharp"}:
        assert mixed(new, replace(old, configuration=name)) == ["cpor"]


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


PLAN = [{"action": "a", "parameters": [], "edges": []}]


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
        "plan": PLAN,
        "peak_rss_mb": 100.25,
    } | changes
    path = folder / run["configuration"] / run["problem"] / f"seed{seed}"
    path.mkdir(parents=True)
    (path / "run.json").write_text(json.dumps(run))
    if verdict:
        (path / "verdict.json").write_text(json.dumps({"result": verdict, "reason": "why", "witness": None}))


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
small = true
solvable = true
expected = ["SOLVED_SATISFICING"]
[[problem]]
name = "built"
suite = "extra"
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


def test_a_stored_run_is_read_completely(tmp_path: Path) -> None:
    (tmp_path / "manifest.toml").write_text(MANIFEST)
    manifest = load_manifest(tmp_path)
    extras: dict[str, Any] = {"also_expected": ["TIMEOUT"], "metrics": {"a": "1"}, "output_stream_bytes": 9}
    extras["planner"] = "1f"
    store(tmp_path / "late", 10, "valid", declared_supported=True, **extras)
    store(tmp_path / "early", 2, None, status="TIMEOUT", plan=None, metrics=None, returncode=None)
    store(tmp_path / "early", 0, "valid", plan=[], configuration="other")
    solved = replace(VALID, problem=manifest["small"], peak_rss_mb=100.25, verdict_reason="why")
    without_actions = replace(solved, metrics={}, declared_supported=None, plan_nodes=0, plan_digest=digest([]))
    ended = replace(
        without_actions, status="TIMEOUT", plan_nodes=None, plan_digest=None, verdict=None, verdict_reason=""
    )
    assert Results.load([tmp_path / "late", tmp_path / "early"], manifest).runs == {
        ("cpor", "small"): [
            replace(ended, seed=2, returncode=None),
            replace(solved, seed=10, plan_nodes=1, plan_digest=digest(PLAN), **extras),
        ],
        ("other", "small"): [replace(without_actions, configuration="other")],
    }
    with pytest.raises(KeyError, match="small"):
        Results.load([tmp_path / "late"], {})


def test_copies_of_a_run_count_once(tmp_path: Path) -> None:
    (tmp_path / "manifest.toml").write_text(MANIFEST)
    results, retry = tmp_path / "results", tmp_path / "retry"
    for seed, seconds in enumerate((0.7, 0.7, 0.7, 8.7, 8.7)):
        store(results, seed, "valid", phases=PHASES | {"solve": seconds})
    once = Results.load([results], load_manifest(tmp_path))
    store(retry, 3, "valid", phases=PHASES | {"solve": 8.7})
    shutil.copytree(results / "cpor", results / "a copy")
    assert Results.load([results, retry, results], once.manifest) == once


@pytest.mark.parametrize(
    ("verdict", "changes"),
    [
        ("valid", {"phases": PHASES | {"solve": 0.8}}),
        ("valid", {"plan": PLAN * 2}),
        ("valid", {"peak_rss_mb": 100.5}),
        ("valid", {"planner": "another build"}),
        ("invalid", {}),
        (None, {}),
        (None, {"status": "TIMEOUT", "set_by": "harness", "plan": None, "phases": {}}),
    ],
    ids=["time", "plan", "memory", "build", "verdict", "not validated", "killed"],
)
def test_different_runs_with_the_same_seed_are_an_error(
    tmp_path: Path, verdict: str | None, changes: dict[str, Any]
) -> None:
    (tmp_path / "manifest.toml").write_text(MANIFEST)
    folders = [tmp_path / "first", tmp_path / "second"]
    store(folders[0], 3, "valid")
    store(folders[1], 3, verdict, **changes)
    first, second = (f"{folder}/cpor/small/seed3/run.json" for folder in folders)
    both = f"{first} and {second} differ, but both are the run of cpor on small with seed 3"
    with pytest.raises(ValueError, match=both):
        Results.load(folders, load_manifest(tmp_path))


def test_messages_of_an_internal_error_count_as_one(tmp_path: Path) -> None:
    (tmp_path / "manifest.toml").write_text(MANIFEST)
    for problem_name, messages in (("small", ["grounding ended after 0.1 s: KeyError", ""]), ("steep", [])):
        store(tmp_path, 0, None, problem=problem_name, status="INTERNAL_ERROR", plan=None, log_messages=messages)
    results = Results.load([tmp_path], load_manifest(tmp_path))
    assert results.of("cpor")["small"][0].error == "grounding ended after 0.1 s: KeyError\n"
    scorer = Scorer(results, ACCEPTANCE["configurations"])
    assert scorer.failure_evidence({})[1] == "ended in a signal: none; error without a message: steep"


def lines(text: str) -> list[str]:
    """The lines of a report without its layout."""
    return [" ".join(line.split()) for line in text.splitlines()]


def test_command_lines(tmp_path: Path, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]) -> None:
    (tmp_path / "manifest.toml").write_text(MANIFEST)
    manifest = load_manifest(tmp_path)
    assert manifest["small"].source == ("--domain", f"{tmp_path}/d.pddl", "--problem", f"{tmp_path}/p.pddl")
    assert manifest["built"].source == ("--builder", "module:function")
    assert [p.guaranteed for p in manifest.values()] == [p.small for p in manifest.values()] == [True, False, False]

    folders = [tmp_path / name for name in ("right", "mixed", "wrong", "killed")]
    right, mixed, wrong, killed = folders
    store(right, 0, "valid")
    store(right, 0, "valid", configuration="third")
    store(mixed, 1, "invalid", phases=PHASES | {"solve": 0.9}, peak_rss_mb=300.0)
    store(mixed, 2, "inconclusive", phases=PHASES | {"solve": 9}, plan=PLAN * 2)
    raised: dict[str, Any] = {"status": "EXCEPTION", "set_by": "harness", "plan": None}
    store(mixed, 3, None, phases=PHASES | {"solve": 50}, **raised)
    store(mixed, 4, "invalid", phases=PHASES | {"solve": 0.8})
    store(wrong, 0, "invalid", configuration="other")
    ended: dict[str, Any] = {"status": "TIMEOUT", "set_by": "harness", "plan": None, "phases": {}}
    store(killed, 0, None, configuration="other", problem="steep", **ended)

    command = [*map(str, reversed(folders)), "--benchmarks", str(tmp_path)]
    monkeypatch.setattr(sys, "argv", ["results", *command])
    results_module.main()
    assert lines(capsys.readouterr().out) == [
        "cpor problems small 1/5 0.85 s 300 MB"
        " SOLVED_SATISFICING 4, EXCEPTION 1, valid 1, invalid 2, inconclusive 1 WRONG",
        "other problems small 0/1 0.70 s 100 MB SOLVED_SATISFICING 1, invalid 1 WRONG",
        "other extra steep 0/1 100 MB killed: TIMEOUT 1 unexpected",
        "third problems small 1/1 0.70 s 100 MB SOLVED_SATISFICING 1, valid 1",
        "",
        "cpor problems solved with every seed 0/1, wrong 1",
        "other problems solved with every seed 0/1, wrong 1",
        "other extra solved with every seed 0/2, wrong 0",
        "third problems solved with every seed 1/1, wrong 0",
    ]
    monkeypatch.setattr(sys, "argv", ["results", *command, "--json"])
    results_module.main()
    rows = json.loads(capsys.readouterr().out)
    assert rows[0]["verdicts"] == {"valid": 1, "invalid": 2, "inconclusive": 1}
    assert [row["plan_nodes"] for row in rows] == [[1, 2], [1], [], [1]]
    for option in ("--check", "--json"):
        monkeypatch.setattr(sys, "argv", ["results", str(right), "typo", str(tmp_path / "mixed" / "cpor"), option])
        with pytest.raises(SystemExit, match=f"^no runs in typo, {mixed}/cpor$"):
            results_module.main()
    for options in ([mixed], [killed, "--json"]):
        monkeypatch.setattr(sys, "argv", ["results", str(right), *map(str, options), "--check", *command[-2:]])
        with pytest.raises(SystemExit, match=r"^1$"):
            results_module.main()
    store(tmp_path / "limited", 1, None, status="TIMEOUT", plan=None, also_expected=["TIMEOUT"])
    expected = [str(right), str(tmp_path / "limited")]
    monkeypatch.setattr(sys, "argv", ["results", *expected, "--check", *command[-2:]])
    results_module.main()
    assert not capsys.readouterr().err
    for seed, planner in enumerate(("new", "old")):
        store(tmp_path / "limited", seed + 2, "valid", planner=planner)
        store(tmp_path / "limited", seed, "valid", planner=planner, configuration=planner)
    with pytest.raises(SystemExit, match=r"^1$"):
        results_module.main()
    sys.argv.remove("--check")
    results_module.main()
    assert capsys.readouterr().err == "the version of the planner changes in the runs of cpor\n" * 2


@pytest.mark.parametrize(
    ("command", "message"),
    [
        ("results .", "no runs in ."),
        ("score .", "not scored, because runs are missing"),
        ("plan_hashes compare one.json two.json", "different or missing plans: small"),
    ],
)
def test_exit_status_of_a_command_that_finds_something_wrong(tmp_path: Path, command: str, message: str) -> None:
    for name in ("one", "two"):
        (tmp_path / f"{name}.json").write_text(json.dumps({"small": name}))
    environment = os.environ | {"PYTHONPATH": str(BENCHMARKS)}
    process = [sys.executable, "-m", *f"harness.{command}".split()]
    ended = subprocess.run(process, cwd=tmp_path, env=environment, capture_output=True, text=True)
    assert (ended.returncode, "Traceback" in ended.stderr) == (1, False)
    assert message in ended.stderr


def test_only_complete_results_are_scored(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]
) -> None:
    (tmp_path / "manifest.toml").write_text(MANIFEST.replace('"small"', '"blocks2"'))
    results = tmp_path / "results"
    ground = {"grounding_seconds": "0.5"}
    for job in jobs(load_configurations().values(), load_manifest(tmp_path)):
        store(
            results, job.seed, "valid", configuration=job.configuration.name, problem=job.problem.name, metrics=ground
        )
    monkeypatch.setattr(sys, "argv", ["score", str(results), "--benchmarks", str(tmp_path)])
    score.main()
    report = lines(capsys.readouterr().out)
    titles = {item["id"]: item["title"] for item in ACCEPTANCE["item"]}
    assert report[:2] == [f"1a 12.00 of 12 {titles['1a']}", "- 0 (none)"]
    assert report[report.index(f"7a ? of 5 {titles['7a']}") + 1] == f"7b ? of 3 {titles['7b']}"
    checklist = next(item["checklist"] for item in ACCEPTANCE["item"] if "checklist" in item)
    assert {f"- {part}" for part in checklist} <= set(report)
    assert "Measured: 28.5 points. Open: 62 points." in report
    assert report[-1] == "Rules that must hold on top of the score: all hold"

    run = results / "cpor" / "blocks2" / "seed3"
    (run / "verdict.json").unlink()
    (run / "run.json").write_text((run / "run.json").read_text().replace("100.25", "3072.0"))
    with pytest.raises(SystemExit, match="1"):
        score.main()
    assert lines(capsys.readouterr().out)[-3:] == [
        "Rules that must hold on top of the score: 2 broken",
        "blocks2 is solvable and has no dead ends, but was not solved with every seed",
        "blocks2 needs 3.0 GB",
    ]
    path = results / "cpor-stream" / "blocks2" / "seed0" / "run.json"
    for file, planner in ((run / "run.json", "new"), (path, "old")):
        file.write_text(json.dumps(json.loads(file.read_text()) | {"planner": planner}))
    with pytest.raises(SystemExit, match=r"^not scored, because the version .* changes in the runs of cpor$"):
        score.main()
    assert not capsys.readouterr().out
    for configuration, planner_of_run in (("cpor", "new"), ("of my own", None)):
        store(results, 5, "valid", configuration=configuration, problem="blocks2", planner=planner_of_run)
    with pytest.raises(SystemExit, match=r"^not scored, .* does not ask for all runs: cpor on blocks2 with seed 5$"):
        score.main()
    assert not capsys.readouterr().out
    for missing in ("cpor/blocks2/seed3", "cpor/blocks2/seed1", "csharp/blocks2/seed2"):
        (results / missing / "run.json").unlink()
    monkeypatch.setattr(sys, "argv", ["score", str(results), str(results), "--benchmarks", str(tmp_path)])
    with pytest.raises(SystemExit, match=r"runs are missing: 2 of cpor, 1 of csharp$"):
        score.main()
    assert not capsys.readouterr().out
