# SPDX-License-Identifier: GPL-3.0-or-later
"""The driver, with a script in place of the interpreter that would do the runs."""

import json
import os
import subprocess
import sys
import threading
import time
from pathlib import Path
from typing import Any

import pytest

from harness.driver import Configuration, Driver, Job, cores, jobs, load_configurations
from harness.manifest import BENCHMARKS, Problem

MANIFEST = """
[domains.family]
dead_ends = false
[[problem]]
name = "probe"
suite = "probes"
family = "family"
domain = "d.pddl"
problem = "p.pddl"
solvable = true
expected = ["SOLVED_SATISFICING"]
[[problem]]
name = "problem"
suite = "problems"
family = "family"
domain = "d.pddl"
problem = "p.pddl"
solvable = true
expected = ["SOLVED_SATISFICING"]
"""
LIMITS = {"memory_gb": 1, "seconds": {"problems": 30, "probes": 1}}


def problem(name: str, suite: str = "problems", parses: bool = True) -> Problem:
    return Problem(name, suite, "family", ("--domain", name), True, False, ("TIMEOUT",), parses)


@pytest.fixture
def stub(tmp_path: Path) -> str:
    """An interpreter whose runs do what their arguments say and count themselves in the file `calls`.

    Every run writes a result without a status first. With "sleep" and "die" it gets no further, with "linger" it does
    not end after its final result. The others return a timeout or, with "plan", a plan.
    """
    script = tmp_path / "stub"
    script.write_text(f"""#!{sys.executable} -IS
import json, os, sys, time
open({str(tmp_path / "calls")!r}, "a").write("x")
def write(**result): open(sys.argv[sys.argv.index("--out") + 1], "w").write(json.dumps(result))
write(declared_supported=False)
if "sleep" in sys.argv: time.sleep(60)
if "die" in sys.argv: os.abort()
plan = [] if "plan" in sys.argv or "linger" in sys.argv else None
write(status="TIMEOUT", set_by="planner", error=None, plan=plan, phases=dict(), declared_supported=True,
      seen=sys.argv, bound_to=list(os.sched_getaffinity(0)))
if "linger" in sys.argv: time.sleep(60)
""")
    script.chmod(0o755)
    return str(script)


def drive(results: Path, *todo: Job, **options: bool) -> int:
    return Driver(results, results, LIMITS, **options).work(todo, [os.sched_getaffinity(0)] * 2)


def files(results: Path, job: Job) -> set[str]:
    return {path.name for path in job.folder(results).iterdir()}


def result_of(results: Path, job: Job) -> dict[str, Any]:
    content: dict[str, Any] = json.loads((job.folder(results) / "run.json").read_text())
    return content


def test_result_of_the_planner_is_completed_and_not_computed_again(tmp_path: Path, stub: str) -> None:
    configuration = Configuration("a", python=stub, arguments=("--param", "k=v"), also_expected=("TIMEOUT",))
    job = Job(configuration, problem("p"), 0)
    assert drive(tmp_path, job) == 0
    result = result_of(tmp_path, job)
    assert (result["status"], result["set_by"], result["returncode"]) == ("TIMEOUT", "planner", 0)
    assert (result["configuration"], result["problem"], result["seed"]) == ("a", "p", 0)
    assert result["also_expected"] == ["TIMEOUT"]
    assert result["seen"][1:] == [
        *["-m", "harness.run", "--domain", "p", "--param", "k=v", "--seed", "0", "--out", "result.json"]
    ]
    assert drive(tmp_path, job) == 0
    assert (tmp_path / "calls").read_text() == "x"
    assert files(tmp_path, job) == {"claim-0", "log.txt", "run.json"}


def test_run_killed_at_a_limit_is_not_tried_with_other_seeds(tmp_path: Path, stub: str) -> None:
    configuration = Configuration("a", python=stub, arguments=["sleep"])
    jobs = [Job(configuration, problem("p", "probes"), seed) for seed in (0, 1)]
    for job in jobs:
        drive(tmp_path, job)
    first, second = (result_of(tmp_path, job) for job in jobs)
    for result in (first, second):
        assert (result["status"], result["set_by"], result["declared_supported"]) == ("TIMEOUT", "harness", False)
    assert first["peak_rss_mb"] > 1
    assert "not run" in second["error"]
    assert (second["returncode"], second["wall_seconds"], second["peak_rss_mb"]) == (None, 0, 0)
    assert (tmp_path / "calls").read_text() == "x"


@pytest.mark.parametrize("arguments", [[], ["die"]], ids=["timeout of the planner", "crash"])
def test_other_seeds_are_tried_after_any_other_failure(tmp_path: Path, stub: str, arguments: list[str]) -> None:
    for seed in (0, 1):
        drive(tmp_path, Job(Configuration("a", python=stub, arguments=arguments), problem("p"), seed))
    assert (tmp_path / "calls").read_text() == "xx"


def test_result_of_a_run_that_does_not_end_is_dropped(tmp_path: Path, stub: str) -> None:
    job = Job(Configuration("a", python=stub, arguments=["linger"]), problem("p", "probes"), 0)
    drive(tmp_path, job)
    result = result_of(tmp_path, job)
    assert (result["set_by"], result["plan"], result["declared_supported"]) == ("harness", None, True)


def test_run_that_writes_no_final_result_is_a_crash(tmp_path: Path, stub: str) -> None:
    job = Job(Configuration("a", python=stub, arguments=["die"]), problem("p"), 0)
    drive(tmp_path, job)
    result = result_of(tmp_path, job)
    assert (result["status"], result["returncode"], result["error"]) == ("CRASH", -6, "no result; exit code -6")
    assert result["declared_supported"] is False


def test_result_of_an_interrupted_run_is_not_taken_for_that_of_the_next(tmp_path: Path) -> None:
    job = Job(Configuration("a", python="false"), problem("p"), 0)
    job.folder(tmp_path).mkdir(parents=True)
    (job.folder(tmp_path) / "result.json").write_text('{"status": "SOLVED_SATISFICING"}')
    drive(tmp_path, job)
    assert result_of(tmp_path, job)["status"] == "CRASH"


def test_validation_can_be_left_to_a_later_call(tmp_path: Path, stub: str) -> None:
    job = Job(Configuration("a", python=stub, arguments=["plan"]), problem("p"), 0)
    drive(tmp_path, job, validate=False)
    assert "verdict.json" not in files(tmp_path, job)
    drive(tmp_path, job)
    drive(tmp_path, job)  # has nothing left to do
    assert files(tmp_path, job) == {"claim-0", "claim-1", "log.txt", "run.json", "validator.txt", "verdict.json"}
    verdict = json.loads((job.folder(tmp_path) / "verdict.json").read_text())
    # The validator fails, because the problem has no PDDL files.
    assert (verdict["result"], verdict["reason"]) == ("inconclusive", "the validator ended with exit code 1")
    assert (tmp_path / "calls").read_text() == "x"


def test_validator_that_reaches_a_limit_is_inconclusive(tmp_path: Path, stub: str) -> None:
    job = Job(Configuration("a", python=stub, arguments=["plan"]), problem("p"), 0)
    drive(tmp_path, job, validate=False)
    Driver(tmp_path, tmp_path, LIMITS | {"memory_gb": 0}).work([job], [os.sched_getaffinity(0)])
    verdict = json.loads((job.folder(tmp_path) / "verdict.json").read_text())
    assert (verdict["result"], verdict["reason"]) == ("inconclusive", "the validator ended with MEMOUT")


def test_runs_are_bound_to_the_cpus_of_their_worker(tmp_path: Path, stub: str) -> None:
    job = Job(Configuration("a", python=stub), problem("p"), 0)
    cpu = max(os.sched_getaffinity(0))
    Driver(tmp_path, tmp_path, LIMITS).work([job], [{cpu}])
    assert result_of(tmp_path, job)["cpus"] == result_of(tmp_path, job)["bound_to"] == [cpu]


def test_cpus_of_a_core_stay_together(monkeypatch: pytest.MonkeyPatch) -> None:
    siblings = {"cpu0": "0,2", "cpu1": "1", "cpu2": "0,2"}
    monkeypatch.setattr(os, "sched_getaffinity", lambda pid: {0, 1, 2})
    monkeypatch.setattr(Path, "read_text", lambda path: siblings[path.parts[-3]])
    assert cores() == [{0, 2}, {1}]


def test_terminated_driver_releases_its_runs_which_can_be_resumed(tmp_path: Path, stub: str) -> None:
    (tmp_path / "manifest.toml").write_text(MANIFEST)
    (tmp_path / "file.toml").write_text(f'[a]\npython = "{stub}"\narguments = ["$ACTION"]\nsuites = ["problems"]')
    options = ["--suites", "probes", "--seeds", "2", "--workers", "1", "--no-validation"]
    command = [sys.executable, "-m", "harness.driver", "results", "a", *options]
    command += ["--benchmarks", ".", "--configuration-file", "file.toml"]
    environment = {**os.environ, "PYTHONPATH": str(BENCHMARKS)}
    driver = subprocess.Popen(command, cwd=tmp_path, env=environment | {"ACTION": "sleep"})
    while not (tmp_path / "calls").exists():
        assert driver.poll() is None
        time.sleep(0.01)
    driver.terminate()
    driver.wait()
    first = tmp_path / "results" / "a" / "probe" / "seed0"
    assert (first / "claim-0" / "released").exists()
    assert not (first / "run.json").exists()
    output = subprocess.check_output(command, cwd=tmp_path, env=environment | {"ACTION": "plan"}, text=True)
    assert "2 runs, 1 at a time" in output
    assert "done; 0 runs are claimed by other drivers" in output
    assert {path.parent for path in tmp_path.glob("results/*/*/*/run.json")} == {first, first.with_name("seed1")}
    assert not list(tmp_path.glob("results/*/*/*/verdict.json"))
    (first.with_name("seed2") / "claim-0").mkdir(parents=True)
    assert subprocess.run([*command, "--seeds", "3"], cwd=tmp_path, env=environment).returncode == 1


def test_unfinished_run_of_another_driver_is_left_to_it(tmp_path: Path, stub: str) -> None:
    job = Job(Configuration("a", python=stub), problem("p"), 0)
    (job.folder(tmp_path) / "claim-0").mkdir(parents=True)
    assert drive(tmp_path, job) == 1
    assert drive(tmp_path, job, supersede=True) == 0
    assert result_of(tmp_path, job)["status"] == "TIMEOUT"


def test_error_stops_the_other_runs_which_can_be_resumed(tmp_path: Path, stub: str) -> None:
    running = Job(Configuration("a", python=stub, arguments=["sleep"]), problem("p"), 0)
    broken = Job(Configuration("b", python="$NO_SUCH_VARIABLE"), problem("p"), 0)
    start = time.monotonic()
    with pytest.raises(KeyError):
        drive(tmp_path, running, broken)
    assert time.monotonic() - start < 20
    assert not (running.folder(tmp_path) / "run.json").exists()
    assert drive(tmp_path, Job(Configuration("a", python=stub), problem("p"), 0)) == 0
    assert result_of(tmp_path, running)["set_by"] == "planner"


def test_error_stops_a_validation(tmp_path: Path, stub: str) -> None:
    job = Job(Configuration("a", python=stub, arguments=["plan"]), problem("p"), 0)
    drive(tmp_path, job, validate=False)
    with pytest.raises(KeyError):
        drive(tmp_path, job, Job(Configuration("b", python="$NO_SUCH_VARIABLE"), problem("p"), 0))
    assert not (job.folder(tmp_path) / "verdict.json").exists()


def test_two_drivers_share_the_runs(tmp_path: Path, stub: str) -> None:
    todo = [Job(Configuration("a", python=stub), problem(f"p{number}"), 0) for number in range(12)]
    drivers = [threading.Thread(target=drive, args=(tmp_path, *todo)) for _ in range(2)]
    for driver in drivers:
        driver.start()
    for driver in drivers:
        driver.join()
    assert (tmp_path / "calls").read_text() == "x" * 12


def test_jobs_go_seed_by_seed_with_the_configurations_side_by_side() -> None:
    manifest = {p.name: p for p in (problem("p"), problem("unreadable", parses=False), problem("q", "probes"))}
    a = Configuration("a", suites=["problems", "probes"], seeds=2)
    b = Configuration("b", problems=["p"])
    assert [(job.seed, job.problem.name, job.configuration.name) for job in jobs([a, b], manifest)] == [
        (0, "p", "a"),
        (0, "p", "b"),
        (0, "q", "a"),
        (1, "p", "a"),
        (1, "q", "a"),
    ]


def test_configuration_file(tmp_path: Path) -> None:
    (tmp_path / "file.toml").write_text('[a]\narguments = ["--timeout", "5"]\nproblems = ["p"]\nseeds = 3\n')
    assert load_configurations(tmp_path / "file.toml") == {
        "a": Configuration("a", arguments=["--timeout", "5"], problems=["p"], seeds=3)
    }
