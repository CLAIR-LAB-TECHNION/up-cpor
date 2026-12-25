# SPDX-License-Identifier: GPL-3.0-or-later
"""The driver, with a script in place of the interpreter that would do the runs."""

import json
import os
import sys
import threading
import time
from pathlib import Path
from typing import Any

import pytest

from harness.driver import Configuration, Driver, Job, jobs, load_configurations
from harness.manifest import Problem

LIMITS = {"memory_gb": 1, "seconds": {"problems": 30, "probes": 1}}


def problem(name: str, suite: str = "problems", parses: bool = True) -> Problem:
    return Problem(name, suite, "family", ("--domain", name), True, False, ("TIMEOUT",), parses)


@pytest.fixture
def stub(tmp_path: Path) -> str:
    """An interpreter whose runs do what their engine parameter says and count themselves in the file `calls`."""
    script = tmp_path / "stub"
    script.write_text(f"""#!{sys.executable}
import json, os, sys, time
open({str(tmp_path / "calls")!r}, "a").write("x")
if "sleep" in sys.argv: time.sleep(60)
if "die" in sys.argv: os.abort()
result = dict(status="TIMEOUT", set_by="planner", error=None, plan=None, phases=dict(), peak_rss_mb=1.0, seen=sys.argv)
json.dump(result, open(sys.argv[sys.argv.index("--out") + 1], "w"))
""")
    script.chmod(0o755)
    return str(script)


def drive(results: Path, *todo: Job, **options: bool) -> int:
    return Driver(results, results, LIMITS, **options).work(todo, [os.sched_getaffinity(0)] * 2)


def result_of(results: Path, job: Job) -> dict[str, Any]:
    content: dict[str, Any] = json.loads((job.folder(results) / "run.json").read_text())
    return content


def test_result_of_the_planner_is_completed_and_not_computed_again(tmp_path: Path, stub: str) -> None:
    job = Job(Configuration("a", python=stub, arguments=("--param", "k=v")), problem("p"), 0)
    assert drive(tmp_path, job) == 0
    result = result_of(tmp_path, job)
    assert (result["status"], result["set_by"], result["returncode"]) == ("TIMEOUT", "planner", 0)
    assert (result["configuration"], result["problem"], result["seed"]) == ("a", "p", 0)
    assert result["seen"][1:] == [
        *["-m", "harness.run", "--domain", "p", "--param", "k=v", "--seed", "0", "--out", "result.json"]
    ]
    assert drive(tmp_path, job) == 0
    assert (tmp_path / "calls").read_text() == "x"


def test_run_killed_at_a_limit_is_not_tried_with_other_seeds(tmp_path: Path, stub: str) -> None:
    configuration = Configuration("a", python=stub, arguments=["sleep"])
    first, second = (Job(configuration, problem("p", "probes"), seed) for seed in (0, 1))
    drive(tmp_path, first)
    drive(tmp_path, second)
    for job in (first, second):
        assert (result_of(tmp_path, job)["status"], result_of(tmp_path, job)["set_by"]) == ("TIMEOUT", "harness")
    assert "not run" in result_of(tmp_path, second)["error"]
    assert (tmp_path / "calls").read_text() == "x"


def test_run_that_writes_no_result_is_a_crash(tmp_path: Path, stub: str) -> None:
    job = Job(Configuration("a", python=stub, arguments=["die"]), problem("p"), 0)
    drive(tmp_path, job)
    result = result_of(tmp_path, job)
    assert (result["status"], result["returncode"], result["error"]) == ("CRASH", -6, "no result; exit code -6")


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
    (tmp_path / "file.toml").write_text('[a]\narguments = ["--timeout", "5"]\nseeds = 3\n')
    assert load_configurations(tmp_path / "file.toml") == {
        "a": Configuration("a", arguments=["--timeout", "5"], seeds=3)
    }
