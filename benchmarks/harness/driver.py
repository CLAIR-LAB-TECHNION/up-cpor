# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs configurations on benchmark problems and validates the plans.

    cd benchmarks; python -m harness.driver RESULTS cpor baseline --suites problems --workers 4

The configurations that start with `cpor` run the up-cpor that is installed, not the one in this repository.

Every run has the folder `RESULTS/<configuration>/<problem>/seed<k>` with `run.json` (the result of `harness.run` and
what the driver adds), `log.txt` and, if a plan was found, `verdict.json`. What exists is not done again, so an
interrupted driver is resumed by starting it again, and another version of a planner or of a problem needs a new folder.
The same command can be started on several machines that share the result folder; each run is then done by one of them.
The exit status is 0 only if all runs asked for are there.
"""

from __future__ import annotations

import argparse
import json
import os
import platform
import signal
import sys
import threading
import tomllib
from collections.abc import Iterable, Sequence
from concurrent.futures import ThreadPoolExecutor, as_completed
from dataclasses import dataclass, replace
from pathlib import Path
from queue import Empty, SimpleQueue
from string import Template
from typing import Any

from harness.claims import claimed
from harness.manifest import BENCHMARKS, Problem, load_manifest
from harness.process import Execution, run_limited

LIMITS = ("TIMEOUT", "MEMOUT")


@dataclass(frozen=True)
class Configuration:
    """One table of `configurations.toml`."""

    name: str
    python: str = sys.executable
    arguments: Sequence[str] = ()
    suites: Sequence[str] = ()
    problems: Sequence[str] = ()
    seeds: int = 1
    also_expected: Sequence[str] = ()

    def selects(self, problem: Problem) -> bool:
        return problem.suite in self.suites or problem.name in self.problems


@dataclass(frozen=True)
class Job:
    configuration: Configuration
    problem: Problem
    seed: int

    def folder(self, results: Path) -> Path:
        return results / self.configuration.name / self.problem.name / f"seed{self.seed}"


def load_configurations(path: Path = BENCHMARKS / "configurations.toml") -> dict[str, Configuration]:
    tables = tomllib.loads(path.read_text())
    return {name: Configuration(name, **table) for name, table in tables.items()}


def jobs(configurations: Iterable[Configuration], manifest: dict[str, Problem]) -> list[Job]:
    """All runs of the configurations: one seed after the other, and the runs to be compared next to each other."""
    selected = [
        Job(configuration, problem, seed)
        for problem in manifest.values()
        for configuration in configurations
        if problem.parses and configuration.selects(problem)
        for seed in range(configuration.seeds)
    ]
    return sorted(selected, key=lambda job: job.seed)


class Driver:
    """Works on a list of jobs with one thread per element of `cpu_sets`, each thread bound to its CPUs."""

    def __init__(
        self, results: Path, benchmarks: Path, limits: dict[str, Any], *, validate: bool = True, supersede: bool = False
    ) -> None:
        self._results = results.resolve()
        self._limits = limits
        self._validate_plans = validate
        self._supersede = supersede
        self._stop = threading.Event()
        path = [str(Path(__file__).resolve().parent.parent), str(benchmarks.resolve())]
        self._environment = {**os.environ, "PYTHONPATH": os.pathsep.join(dict.fromkeys(path))}

    def work(self, jobs: Sequence[Job], cpu_sets: Sequence[set[int]]) -> int:
        """Do all jobs that no other driver has claimed. Returns how many are left to other drivers."""
        queue: SimpleQueue[Job] = SimpleQueue()
        for job in jobs:
            queue.put(job)
        with ThreadPoolExecutor(len(cpu_sets)) as pool:
            workers = [pool.submit(self._work, queue, cpus) for cpus in cpu_sets]
            try:
                return sum(worker.result() for worker in as_completed(workers))
            except BaseException:
                self._stop.set()
                raise

    def _work(self, queue: SimpleQueue[Job], cpus: set[int]) -> int:
        os.sched_setaffinity(0, cpus)  # of this thread; its child processes inherit it
        left = 0
        while not self._stop.is_set():
            try:
                job = queue.get_nowait()
            except Empty:
                break
            folder = job.folder(self._results)
            if self._is_done(folder):
                continue
            with claimed(folder, supersede=self._supersede) as mine:
                if not mine:
                    left += 1
                    continue
                result = _read(folder / "run.json") or self._execute(job, folder)
                if result is not None:
                    self._validate(job, folder, result)
                    print(f"{result['status']:24} {result['wall_seconds']:7.1f} s  {folder}", flush=True)
        return left

    def _is_done(self, folder: Path) -> bool:
        result = _read(folder / "run.json")
        return result is not None and not self._lacks_verdict(folder, result)

    def _lacks_verdict(self, folder: Path, result: dict[str, Any]) -> bool:
        return self._validate_plans and result["plan"] is not None and not (folder / "verdict.json").exists()

    def _execute(self, job: Job, folder: Path) -> dict[str, Any] | None:
        """Do the run and store its result; None if the driver was stopped.

        If seed 0 was killed at a limit, the other seeds are recorded as killed at that limit without running them.
        """
        run: dict[str, Any] = {
            "configuration": job.configuration.name,
            "problem": job.problem.name,
            "seed": job.seed,
            "also_expected": job.configuration.also_expected,
        }
        (folder / "verdict.json").unlink(missing_ok=True)  # is on an earlier run, which was deleted
        first = _read(replace(job, seed=0).folder(self._results) / "run.json")
        if first is not None and first["set_by"] == "harness" and first["status"] in LIMITS:
            error = "not run, because seed 0 ended this way"
            result = run | _killed(first["status"], error, first)
            _write(folder / "run.json", result)
            return result

        output = folder / "result.json"
        output.unlink(missing_ok=True)
        command = [_expand(job.configuration.python), "-m", "harness.run", *job.problem.source]
        command += [*map(_expand, job.configuration.arguments), "--seed", f"{job.seed}", "--out", output.name]
        execution = self._run(job, folder, command, "log.txt")
        if self._stop.is_set():
            return None
        result = _read(output) or {}
        if execution.exceeded or "status" not in result:
            error = f"no result; exit code {execution.returncode}"
            result = _killed(execution.exceeded or "CRASH", error, result)
        result |= run | {
            "command": command,
            "wall_seconds": execution.seconds,
            "returncode": execution.returncode,
            "peak_rss_mb": execution.peak_rss_mb,
            "host": platform.node(),
            "cpus": sorted(os.sched_getaffinity(0)),
        }
        _write(folder / "run.json", result)
        output.unlink(missing_ok=True)
        return result

    def _validate(self, job: Job, folder: Path, result: dict[str, Any]) -> None:
        """Store the verdict on the plan of a run. A validator that ends without one is inconclusive."""
        if not self._lacks_verdict(folder, result):
            return
        output = folder / "verdict.tmp"
        output.unlink(missing_ok=True)  # an interrupted validation of an earlier run may have left one
        command = [sys.executable, "-m", "harness.validator", *job.problem.source, "run.json", "--out", output.name]
        execution = self._run(job, folder, command, "validator.txt")
        if self._stop.is_set():
            return
        verdict = _read(output)
        reason = f"the validator ended with {execution.exceeded or f'exit code {execution.returncode}'}"
        _write(folder / "verdict.json", verdict or {"result": "inconclusive", "reason": reason, "witness": None})

    def _run(self, job: Job, folder: Path, command: Sequence[str], log: str) -> Execution:
        return run_limited(
            command,
            directory=folder,
            log=folder / log,
            environment=self._environment,
            seconds=self._limits["seconds"][job.problem.suite],
            memory_gb=self._limits["memory_gb"],
            stop=self._stop,
        )


def _killed(status: str, error: str, known: dict[str, Any]) -> dict[str, Any]:
    """The result of a run that wrote none, or that was killed. `known` is what was written before solve()."""
    return {
        "status": status,
        "set_by": "harness",
        "error": error,
        "planner": known.get("planner"),
        "declared_supported": known.get("declared_supported"),
        "plan": None,
        "phases": {},
        "returncode": None,
        "wall_seconds": 0.0,
        "peak_rss_mb": 0.0,
    }


def _expand(text: str) -> str:
    """Replace $VARIABLE by its value in the environment. It is an error if it has none."""
    return Template(text).substitute(os.environ)


def _read(path: Path) -> dict[str, Any] | None:
    """The JSON object in a file, or None if there is no complete one."""
    try:
        content: dict[str, Any] = json.loads(path.read_text())
    except (FileNotFoundError, json.JSONDecodeError):
        return None
    return content


def _write(path: Path, content: dict[str, Any]) -> None:
    """Write a JSON file so that it is never seen incomplete."""
    temporary = path.with_suffix(".tmp")
    temporary.write_text(json.dumps(content))
    temporary.replace(path)


def cores() -> list[set[int]]:
    """The CPUs this process may use, grouped by physical core."""
    groups: dict[str, set[int]] = {}
    for cpu in sorted(os.sched_getaffinity(0)):
        siblings = Path(f"/sys/devices/system/cpu/cpu{cpu}/topology/thread_siblings_list").read_text()
        groups.setdefault(siblings, set()).add(cpu)
    return list(groups.values())


def main() -> None:
    parser = argparse.ArgumentParser(description="Run configurations on benchmark problems and validate the plans.")
    parser.add_argument("results", type=Path)
    parser.add_argument("configurations", nargs="+", metavar="configuration")
    parser.add_argument("--suites", type=lambda text: tuple(text.split(",")), help="instead of those configured")
    parser.add_argument("--problems", type=lambda text: tuple(text.split(",")), help="instead of those configured")
    parser.add_argument("--seeds", type=int, help="number of seeds, instead of the one configured")
    parser.add_argument("--workers", type=int, help="runs at a time; by default one per physical core")
    parser.add_argument("--benchmarks", type=Path, default=BENCHMARKS, help="directory of the manifest")
    parser.add_argument("--configuration-file", type=Path, default=BENCHMARKS / "configurations.toml")
    parser.add_argument("--no-validation", action="store_true", help="leave the plans to a later call")
    parser.add_argument(
        "--supersede", action="store_true", help="take over runs claimed by other drivers; none may be running"
    )
    arguments = parser.parse_args()
    signal.signal(signal.SIGTERM, signal.default_int_handler)

    configured = load_configurations(arguments.configuration_file)
    selection: dict[str, Any] = {}
    if arguments.suites or arguments.problems:
        selection = {"suites": arguments.suites or (), "problems": arguments.problems or ()}
    if arguments.seeds:
        selection["seeds"] = arguments.seeds
    chosen = [replace(configured[name], **selection) for name in arguments.configurations]
    cpu_sets = cores()[: arguments.workers]
    todo = jobs(chosen, load_manifest(arguments.benchmarks))
    limits = tomllib.loads((BENCHMARKS / "limits.toml").read_text())["run"]
    print(f"{len(todo)} runs, {len(cpu_sets)} at a time", flush=True)
    driver = Driver(
        arguments.results,
        arguments.benchmarks,
        limits,
        validate=not arguments.no_validation,
        supersede=arguments.supersede,
    )
    left = driver.work(todo, cpu_sets)
    print(f"done; {left} runs are claimed by other drivers", flush=True)
    if left:
        sys.exit(1)


if __name__ == "__main__":
    main()
