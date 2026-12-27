# SPDX-License-Identifier: GPL-3.0-or-later
"""Scores result folders by `acceptance.toml` and checks the rules of `limits.toml`.

    cd benchmarks; python -m harness.score RESULTS...

Nothing is scored unless exactly the runs are there that `configurations.toml` asks for, apart from other
configurations, and each planner was the same version in all of its runs. An item is listed with its points, or with "?"
if a reviewer has to decide. The exit status is 1 if nothing is scored or a rule is broken.
"""

from __future__ import annotations

import argparse
import statistics
import sys
import tomllib
from collections import Counter
from collections.abc import Callable, Iterable, Iterator
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from harness.driver import jobs, load_configurations
from harness.manifest import BENCHMARKS, load_manifest
from harness.results import Results, Run

Item = dict[str, Any]
Finding = tuple[float | None, str]
"""The points of an item, or None if they cannot be computed, and what they are based on."""


@dataclass(frozen=True)
class Scorer:
    """Computes the acceptance items. Each public method is one `measure`."""

    results: Results
    configurations: dict[str, Any]

    def _scored(self, suites: Iterable[str] | None = None) -> dict[str, list[Run]]:
        return self.results.of(self.configurations["scored"], suites)

    def _reference_and_scored(self, suites: Iterable[str]) -> tuple[set[str], set[str]] | None:
        """The problems each of the two solved, or None if one of them has no runs."""
        names = (self.configurations["reference"], self.configurations["scored"])
        if not all(self.results.of(name, suites) for name in names):
            return None
        return self.results.solved(names[0], suites), self.results.solved(names[1], suites)

    def _checked_runs(self) -> Iterator[Run]:
        """All runs of the scored planner with its support check."""
        for name in _checked(self.configurations):
            for runs in self.results.of(name).values():
                yield from runs

    def wrong_answers(self, item: Item) -> Finding:
        # The planner never proves that a problem is unsolvable, so saying so is wrong even where it is true.
        runs = list(self._checked_runs())
        wrong = {run.problem.name for run in runs if run.wrong or run.status == "UNSOLVABLE_PROVEN"}
        undecided = {run.problem.name for run in runs if run.undecided}
        if undecided:
            return None, f"plans without a verdict: {_names(undecided)}"
        return _count(item, wrong, runs)

    def crashes(self, item: Item) -> Finding:
        # What happens when the address space is exhausted has an item of its own.
        runs = [run for run in self._checked_runs() if run.configuration != self.configurations["address_space"]]
        return _count(item, {run.problem.name for run in runs if run.crashed}, runs)

    def failure_evidence(self, item: Item) -> Finding:
        failed = [run for run in self._checked_runs() if run.crashed]
        signals = {run.problem.name for run in failed if run.returncode is not None and run.returncode < 0}
        silent = {run.problem.name for run in failed if not run.error}
        return None, f"ended in a signal: {_names(signals)}; error without a message: {_names(silent)}"

    def unsolvable_problems(self, item: Item) -> Finding:
        groups = {name: runs for name, runs in self._scored(item["suites"]).items() if not runs[0].problem.solvable}
        failed = _unexpected(groups)
        share = 1 - len(failed) / len(groups) if groups else None
        return share and share * item["points"], f"{len(groups)} problems; not as expected: {_names(failed)}"

    def rejections(self, item: Item) -> Finding:
        groups = {
            name: runs for name, runs in self._scored().items() if runs[0].problem.expected == ("UNSUPPORTED_PROBLEM",)
        }
        failed = _unexpected(groups)
        points = float(not failed) * item["points"] if groups else None
        return points, f"{len(groups)} problems; not rejected: {_names(failed)}"

    def timeouts(self, item: Item) -> Finding:
        shares, evidence = [], []
        for configuration, limit in self.configurations["timeouts"].items():
            for name, runs in self.results.of(configuration).items():
                for run in runs:
                    seconds = run.phases.get("solve", float("inf"))
                    evidence.append(f"{name} with {limit} s: {run.status} after {seconds:.1f} s")
                    if run.verdict == "valid" and seconds <= limit:
                        continue  # solved in time, which says nothing about the timeout
                    stopped = run.set_by == "planner" and run.status in ("TIMEOUT", "UNSOLVABLE_INCOMPLETELY")
                    in_time = seconds <= limit + max(5, 0.2 * limit)
                    shares.append(0.0 if not stopped else 1.0 if in_time else 0.5)
        return (min(shares) * item["points"] if shares else None), "; ".join(evidence) or "no runs"

    def memory_exhaustion(self, item: Item) -> Finding:
        runs = [run for group in self.results.of(self.configurations["address_space"]).values() for run in group]
        exhausted = [run for run in runs if run.verdict != "valid"]
        evidence = "; ".join(f"{run.problem.name}: {run.status} {run.error or ''}".rstrip() for run in runs)
        if not exhausted:
            return None, evidence or "no runs"
        fine = all(
            run.returncode == 0
            and (run.status in ("MEMOUT", "INTERNAL_ERROR") or (run.error or "").startswith("MemoryError"))
            and not run.killed
            for run in exhausted
        )
        return float(fine) * item["points"], evidence

    def seed_evidence(self, item: Item) -> Finding:
        return None, f"plans differ between seeds on: {_names(self._seed_sensitive())}"

    def _seed_sensitive(self) -> set[str]:
        plans = {name: {run.plan_digest for run in runs} - {None} for name, runs in self._scored().items()}
        return {name for name, digests in plans.items() if len(digests) > 1}

    def nondeterministic_plans(self, item: Item) -> Finding:
        compared, different = [], set()
        for name, repeated in self.results.of(self.configurations["repeated"]).items():
            first = {run.seed: run for run in self._scored().get(name, [])}
            for run in repeated:
                other = first.get(run.seed)
                if other and other.solved and other.phases["solve"] < item["solve_seconds"]:
                    compared.append(run)
                    if run.plan_digest != other.plan_digest:
                        different.add(name)
        return _count(item, different, compared)

    def mixed_validity(self, item: Item) -> Finding:
        groups = self._scored()
        mixed = {name for name, runs in groups.items() if {"valid", "invalid"} <= {run.verdict for run in runs}}
        return _count(item, mixed, groups)

    def coverage(self, item: Item) -> Finding:
        solved = self._reference_and_scored(item["suites"])
        if solved is None:
            return None, "no runs of both planners"
        reference, scored = solved
        gain = len(scored) - len(reference)
        base = item["points_at_reference"]
        if gain >= 0:
            points = base + (item["points"] - base) * min(1.0, gain / item["gain_for_full_points"])
        else:
            points = base * len(scored) / len(reference)
        evidence = f"{len(scored)} against {len(reference)}; lost: {_names(reference - scored)}"
        return points, f"{evidence}; gained: {_names(scored - reference)}"

    def speedup(self, item: Item) -> Finding:
        solved = self._reference_and_scored(["problems"])
        if solved is None or not solved[0] & solved[1]:
            return None, "no problem that both planners solve"

        def seconds(role: str, name: str) -> float:
            runs = self.results.runs[self.configurations[role], name]
            return statistics.median(run.end_to_end_seconds for run in runs)

        ratios = [seconds("reference", name) / seconds("scored", name) for name in solved[0] & solved[1]]
        return _by_bounds(item, statistics.geometric_mean(ratios), f"over {len(ratios)} problems")

    def scaling(self, item: Item) -> Finding:
        solved = self._reference_and_scored(["problems"])
        if solved is None:
            return None, "no runs of both planners"
        sizes = [max((i for i, name in enumerate(item["problems"]) if name in own), default=-1) for own in solved]
        reference, scored = sizes
        evidence = " against ".join("none" if size < 0 else item["problems"][size] for size in (scored, reference))
        return float(min(item["points"], max(0, item["points"] - 1 + scored - reference))) * (scored >= 0), evidence

    def overhead(self, item: Item) -> Finding:
        runs = [run for name in item["problems"] for run in self._scored().get(name, []) if run.set_by == "planner"]
        metric = item["grounding_metric"]
        if not runs or any(metric not in run.metrics for run in runs):
            return None, f"no runs that report the metric {metric}"
        seconds = [
            run.phases["import_planner"] + run.phases["engine_setup"] + float(run.metrics[metric]) for run in runs
        ]
        return _by_bounds(item, statistics.median(seconds), "s")

    def peak_memory(self, item: Item) -> Finding:
        peaks = {run.peak_rss_mb / 1024: name for name, runs in self._scored(["problems"]).items() for run in runs}
        return _by_bounds(item, max(peaks), f"GB on {peaks[max(peaks)]}") if peaks else (None, "no runs")

    def plan_structure(self, item: Item) -> Finding:
        plans = [run for run in self._checked_runs() if run.plan_nodes is not None]
        malformed = {run.problem.name for run in plans if run.verdict_reason.startswith("malformed")}
        return (float(not malformed) * item["points"] if plans else None), f"malformed: {_names(malformed)}"

    def declared_support(self, item: Item) -> Finding:
        groups = self.results.of(self.configurations["unchecked"], item["suites"])
        unknown = {name for name, runs in groups.items() if runs[0].declared_supported is None}
        if unknown:
            return None, f"ended before the support was known: {_names(unknown)}"
        disagreeing = {
            name for name, runs in groups.items() if runs[0].declared_supported != all(run.solved for run in runs)
        }
        if not groups:
            return None, "no runs"
        return _by_bounds(item, 1 - len(disagreeing) / len(groups), f"; not on: {_names(disagreeing)}")

    def engine_parameters(self, item: Item) -> Finding:
        timeout, _ = self.timeouts({"points": 1})
        streams = [run for runs in self.results.of(self.configurations["output_stream"]).values() for run in runs]
        if timeout is None or not streams:
            return None, "no runs"
        effects = {
            "timeout": timeout > 0,
            "output_stream": all(run.output_stream_bytes > 0 for run in streams),
            "random_seed": bool(self._seed_sensitive()),
        }
        points = round(2 * item["points"] * sum(effects.values()) / len(effects)) / 2
        return points, f"without effect: {_names(name for name, has_effect in effects.items() if not has_effect)}"


def _checked(names: dict[str, Any]) -> list[str]:
    """The configurations of the scored planner with its support check."""
    return [names["scored"], names["repeated"], *names["timeouts"], names["address_space"], names["output_stream"]]


def _names(names: Iterable[str]) -> str:
    return ", ".join(sorted(names)) or "none"


def _by_bounds(item: Item, value: float, unit: str) -> Finding:
    if "at_most" in item:
        points = next((points for bound, points in item["at_most"] if value <= bound), 0)
    else:
        points = next((points for bound, points in item["at_least"] if value >= bound), 0)
    return float(points), f"{value:.3g} {unit}"


def _count(item: Item, problems: set[str], runs: Iterable[object]) -> Finding:
    if not runs:
        return None, "no runs"
    return _by_bounds(item, len(problems), f"({_names(problems)})")


def _unexpected(groups: dict[str, list[Run]]) -> set[str]:
    """The problems on which some run did not end as the manifest expects."""
    return {name for name, runs in groups.items() if not all(run.as_expected for run in runs)}


def broken_rules(results: Results, configurations: dict[str, Any], rules: dict[str, Any]) -> list[str]:
    """What stands against a release whatever the score is."""
    scored, baseline, reference = (configurations[role] for role in ("scored", "baseline", "reference"))
    broken = []
    for problem in results.manifest.values():
        if problem.guaranteed and problem.name not in results.solved(scored):
            broken.append(f"{problem.name} is solvable and has no dead ends, but was not solved with every seed")
    for name, runs in results.of(scored, ["problems"]).items():
        peak = max(run.peak_rss_mb for run in runs) / 1024
        if peak > rules["memory_gb"]:
            broken.append(f"{name} needs {peak:.1f} GB")

    def seconds(configuration: str, name: str) -> float:
        return statistics.median(run.phases["solve"] for run in results.runs[configuration, name])

    solved = results.solved(scored, ["problems"])
    for name in sorted(solved & results.solved(baseline, ["problems"])):
        own, other = seconds(scored, name), seconds(baseline, name)
        if results.manifest[name].solvable and own > max(
            other * rules["baseline_factor"], other + rules["baseline_seconds"]
        ):
            broken.append(f"{name} takes {own:.2f} s, the baseline {other:.2f} s")
    common = solved & results.solved(reference, ["problems"])
    if common:
        speedup = statistics.geometric_mean(seconds(reference, name) / seconds(scored, name) for name in common)
        if speedup < rules["reference_speedup"]:
            broken.append(f"solve() has a geometric mean speedup of {speedup:.2f} over the reference")
    name = rules["reference_problem"]
    if name in common and seconds(scored, name) > rules["reference_factor"] * seconds(reference, name):
        broken.append(f"{name} takes {seconds(scored, name):.2f} s, the reference {seconds(reference, name):.2f} s")
    return broken


def missing_and_additional_runs(results: Results) -> tuple[Counter[str], list[str]]:
    """The runs that `configurations.toml` asks for and that do not exist, as their number per configuration, and those
    of the same configurations that it does not ask for. Medians with other seeds could not be compared."""
    configurations = load_configurations()
    present = {
        (run.configuration, run.problem.name, run.seed)
        for name in configurations
        for runs in results.of(name).values()
        for run in runs
    }
    wanted = {
        (job.configuration.name, job.problem.name, job.seed) for job in jobs(configurations.values(), results.manifest)
    }
    additional = [f"{name} on {problem} with seed {seed}" for name, problem, seed in sorted(present - wanted)]
    return Counter(name for name, _, _ in wanted - present), additional


def mixed_planners(results: Results, configurations: dict[str, Any]) -> list[str]:
    """The planners with runs of different versions, by their main configuration."""
    planners = [[configurations[role]] for role in ("baseline", "reference")]
    planners.append([*_checked(configurations), configurations["unchecked"]])
    return [names[0] for names in planners if not results.of_one_planner(names)]


def main() -> None:
    parser = argparse.ArgumentParser(description="Score result folders by the acceptance criteria.")
    parser.add_argument("results", type=Path, nargs="+")
    parser.add_argument("--benchmarks", type=Path, default=BENCHMARKS, help="directory of the manifest")
    arguments = parser.parse_args()
    results = Results.load(arguments.results, load_manifest(arguments.benchmarks))
    missing, additional = missing_and_additional_runs(results)
    if missing:
        counts = ", ".join(f"{count} of {name}" for name, count in sorted(missing.items()))
        sys.exit(f"not scored, because runs are missing: {counts}")
    if additional:
        sys.exit(f"not scored, because configurations.toml does not ask for all runs: {', '.join(additional)}")
    acceptance = tomllib.loads((BENCHMARKS / "acceptance.toml").read_text())
    configurations = acceptance["configurations"]
    mixed = mixed_planners(results, configurations)
    if mixed:
        sys.exit(f"not scored, because the version of the planner changes in the runs of {', '.join(mixed)}")
    scorer = Scorer(results, configurations)

    points, open_points = 0.0, 0.0
    for item in acceptance["item"]:
        measure: Callable[[Item], Finding] | None = getattr(scorer, item["measure"]) if "measure" in item else None
        value, evidence = measure(item) if measure else (None, "")
        if value is None:
            open_points += item["points"]
        else:
            points += value
        print(f"{item['id']:16} {'?' if value is None else f'{value:.2f}':>5} of {item['points']:2}  {item['title']}")
        for line in [evidence, *item.get("checklist", [])]:
            if line:
                print(f"{'':30} - {line}")
    print(f"\nMeasured: {points:.1f} points. Open: {open_points:g} points.")

    rules = tomllib.loads((BENCHMARKS / "limits.toml").read_text())["rules"]
    broken = broken_rules(results, configurations, rules)
    print("\nRules that must hold on top of the score: " + ("all hold" if not broken else f"{len(broken)} broken"))
    for reason in broken:
        print(f"  {reason}")
    if broken:
        sys.exit(1)


if __name__ == "__main__":
    main()
