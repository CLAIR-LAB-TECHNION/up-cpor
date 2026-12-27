# SPDX-License-Identifier: GPL-3.0-or-later
"""Reads the result folders of the driver and summarises them per configuration and problem.

cd benchmarks; python -m harness.results RESULTS... [--json] [--check]
"""

from __future__ import annotations

import argparse
import json
import statistics
import sys
from collections import Counter
from collections.abc import Iterable, Sequence
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from harness.driver import LIMITS
from harness.manifest import BENCHMARKS, Problem, load_manifest
from harness.plan_graph import digest


@dataclass(frozen=True)
class Run:
    """One stored run.

    `error` is the message of the harness, or for an internal error those of the planner. `verdict` is that of the
    validator, or None if there is none.
    """

    configuration: str
    problem: Problem
    also_expected: Sequence[str]
    seed: int
    status: str
    set_by: str
    error: str | None
    returncode: int | None
    phases: dict[str, float]
    metrics: dict[str, str]
    declared_supported: bool | None
    peak_rss_mb: float
    output_stream_bytes: int
    plan_nodes: int | None
    plan_digest: str | None
    verdict: str | None
    verdict_reason: str

    @property
    def solved(self) -> bool:
        """A valid plan, or for an unsolvable problem the answer that it is, or seems to be, unsolvable."""
        if self.problem.solvable:
            return self.verdict == "valid"
        return self.status in ("UNSOLVABLE_PROVEN", "UNSOLVABLE_INCOMPLETELY")

    @property
    def wrong(self) -> bool:
        """An invalid plan, or a solvable problem called unsolvable."""
        return self.verdict == "invalid" or (self.problem.solvable and self.status == "UNSOLVABLE_PROVEN")

    @property
    def killed(self) -> bool:
        """Killed by the driver at a limit."""
        return self.set_by == "harness" and self.status in LIMITS

    @property
    def crashed(self) -> bool:
        """Ended by an exception, a signal or an internal error, before or after it had a result."""
        failed = self.set_by == "harness" or self.status == "INTERNAL_ERROR" or self.returncode != 0
        return failed and not self.killed

    @property
    def undecided(self) -> bool:
        """It returned a plan that has no verdict, or an inconclusive one."""
        return self.plan_nodes is not None and self.verdict not in ("valid", "invalid")

    @property
    def as_expected(self) -> bool:
        """The manifest or the configuration accepts the planner's status, and the plan it has or claims is valid."""
        expected = (*self.problem.expected, *self.also_expected)
        plan_is_fine = self.verdict == "valid" or (self.plan_nodes is None and self.status != "SOLVED_SATISFICING")
        return self.set_by == "planner" and self.status in expected and plan_is_fine and not self.crashed

    @property
    def end_to_end_seconds(self) -> float:
        return sum(self.phases[phase] for phase in ("import_planner", "parse", "engine_setup", "solve"))


@dataclass(frozen=True)
class Results:
    """All runs, by configuration name and problem name, ordered by seed."""

    manifest: dict[str, Problem]
    runs: dict[tuple[str, str], list[Run]]

    @classmethod
    def load(cls, folders: Iterable[Path], manifest: dict[str, Problem]) -> Results:
        """Read all runs below `folders`. A run of a problem that is not in the manifest is an error."""
        runs: dict[tuple[str, str], list[Run]] = {}
        for folder in folders:
            for path in folder.glob("*/*/seed*/run.json"):
                run = _load_run(path, manifest)
                runs.setdefault((run.configuration, run.problem.name), []).append(run)
        for group in runs.values():
            group.sort(key=lambda run: run.seed)
        return cls(manifest, runs)

    def of(self, configuration: str, suites: Iterable[str] | None = None) -> dict[str, list[Run]]:
        """The runs of a configuration by problem name, on some or all suites."""
        return {
            name: runs
            for (owner, name), runs in self.runs.items()
            if owner == configuration and (suites is None or self.manifest[name].suite in suites)
        }

    def solved(self, configuration: str, suites: Iterable[str] | None = None) -> set[str]:
        """The problems that a configuration solved with every seed."""
        return {name for name, runs in self.of(configuration, suites).items() if all(run.solved for run in runs)}


def _load_run(path: Path, manifest: dict[str, Problem]) -> Run:
    data = json.loads(path.read_text())
    plan = data["plan"]
    verdict_file = path.with_name("verdict.json")
    verdict = json.loads(verdict_file.read_text()) if verdict_file.exists() else {}
    return Run(
        configuration=data["configuration"],
        problem=manifest[data["problem"]],
        also_expected=data.get("also_expected", ()),
        seed=data["seed"],
        status=data["status"],
        set_by=data["set_by"],
        error="\n".join(data["log_messages"]) if data["status"] == "INTERNAL_ERROR" else data["error"],
        returncode=data["returncode"],
        phases=data["phases"],
        metrics=data.get("metrics") or {},
        declared_supported=data.get("declared_supported"),
        peak_rss_mb=data["peak_rss_mb"],
        output_stream_bytes=data.get("output_stream_bytes", 0),
        plan_nodes=None if plan is None else len(plan),
        plan_digest=None if plan is None else digest(plan),
        verdict=verdict.get("result"),
        verdict_reason=verdict.get("reason", ""),
    )


def solve_seconds(runs: Iterable[Run]) -> float | None:
    """The median time of solve() over the runs that returned."""
    times = [run.phases["solve"] for run in runs if run.set_by == "planner"]
    return statistics.median(times) if times else None


def summary(results: Results) -> list[dict[str, Any]]:
    """One row per configuration and problem."""
    rows = []
    for (configuration, name), runs in sorted(results.runs.items()):
        rows.append(
            {
                "configuration": configuration,
                "suite": results.manifest[name].suite,
                "problem": name,
                "runs": len(runs),
                "solved": sum(run.solved for run in runs),
                "wrong": sum(run.wrong for run in runs),
                "as_expected": sum(run.as_expected for run in runs),
                "statuses": dict(Counter(f"{'killed: ' if run.killed else ''}{run.status}" for run in runs)),
                "verdicts": dict(Counter(run.verdict for run in runs if run.verdict)),
                "solve_seconds": solve_seconds(runs),
                "peak_rss_mb": max(run.peak_rss_mb for run in runs),
                "plan_nodes": sorted({run.plan_nodes for run in runs if run.plan_nodes is not None}),
            }
        )
    return rows


def _print_table(results: Results, rows: list[dict[str, Any]]) -> None:
    for row in rows:
        seconds = "" if row["solve_seconds"] is None else f"{row['solve_seconds']:.2f} s"
        outcomes = ", ".join(f"{k} {v}" for k, v in (row["statuses"] | row["verdicts"]).items())
        note = "WRONG" if row["wrong"] else "" if row["as_expected"] == row["runs"] else "unexpected"
        columns = f"{row['configuration']:16} {row['suite']:12} {row['problem']:40} {row['solved']}/{row['runs']}"
        print(f"{columns} {seconds:>10} {row['peak_rss_mb']:7.0f} MB  {outcomes}  {note}".rstrip())
    print()
    totals = Counter(problem.suite for problem in results.manifest.values())
    for configuration in dict.fromkeys(row["configuration"] for row in rows):
        for suite in dict.fromkeys(row["suite"] for row in rows if row["configuration"] == configuration):
            wrong = sum(any(run.wrong for run in runs) for runs in results.of(configuration, [suite]).values())
            solved = len(results.solved(configuration, [suite]))
            print(f"{configuration:16} {suite:12} solved with every seed {solved}/{totals[suite]}, wrong {wrong}")


def main() -> None:
    parser = argparse.ArgumentParser(description="Summarise result folders.")
    parser.add_argument("results", type=Path, nargs="+")
    parser.add_argument("--benchmarks", type=Path, default=BENCHMARKS, help="directory of the manifest")
    parser.add_argument("--json", action="store_true", help="print the rows as JSON")
    parser.add_argument(
        "--check",
        action="store_true",
        help="exit with status 1 if there is no run or an unexpected one (the driver does so if one is missing)",
    )
    arguments = parser.parse_args()
    results = Results.load(arguments.results, load_manifest(arguments.benchmarks))
    rows = summary(results)
    if arguments.json:
        print(json.dumps(rows, indent=1))
    else:
        _print_table(results, rows)
    if arguments.check and not (rows and all(row["as_expected"] == row["runs"] for row in rows)):
        sys.exit(1)


if __name__ == "__main__":
    main()
