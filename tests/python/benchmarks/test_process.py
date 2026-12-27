# SPDX-License-Identifier: GPL-3.0-or-later
import ctypes
import os
import signal
import subprocess
import sys
import threading
import time
from collections.abc import Callable
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from types import SimpleNamespace
from typing import Any

import pytest

from harness import process
from harness.manifest import BENCHMARKS
from harness.process import Execution, descendants, resident_bytes, run_limited

# Starts a child in a session of its own, writes its process number to the file `child`, and sleeps for some seconds.
WITH_CHILD = ["sh", "-c", "setsid sleep 60 & echo $! > child; sleep $0"]


def run(directory: Path, *command: str, **limits: Any) -> Execution:
    options: dict[str, Any] = {"seconds": 30, "memory_gb": 1, "stop": threading.Event()} | limits
    return run_limited(command, directory=directory, log=directory / "log", environment=os.environ, **options)


def has_ended(pid: int) -> bool:
    try:
        state = Path(f"/proc/{pid}/stat").read_text().rpartition(")")[2].split()[0]
    except (FileNotFoundError, ProcessLookupError):
        return True
    return state in "XZ"  # dead, or waiting for its parent to notice


def wait_until(condition: Callable[[], bool]) -> bool:
    deadline = time.monotonic() + 30
    while not condition() and time.monotonic() < deadline:
        time.sleep(0.01)
    return condition()


def child_was_started(directory: Path) -> bool:
    return (directory / "child").exists() and (directory / "child").read_text() != ""


def child_was_killed(directory: Path) -> bool:
    return has_ended(int((directory / "child").read_text()))


def test_command_that_ends(tmp_path: Path) -> None:
    execution = run(tmp_path, "sh", "-c", "cat; echo out; echo err >&2; exit 3")  # `cat` gets no input
    assert (execution.returncode, execution.exceeded) == (3, None)
    assert sorted((tmp_path / "log").read_text().split()) == ["err", "out"]


def test_command_that_kills_its_process_group_does_not_kill_its_supervisor(tmp_path: Path) -> None:
    execution = run(tmp_path, "sh", "-c", "kill 0")
    assert (execution.returncode, execution.exceeded) == (-signal.SIGTERM, None)


def test_supervision_adds_no_noticeable_time(tmp_path: Path) -> None:
    assert any(run(tmp_path, "true").seconds < 0.9 for _ in range(10))  # the machine may be slow for a while


def test_command_that_does_not_exist(tmp_path: Path) -> None:
    with pytest.raises(subprocess.CalledProcessError):
        run(tmp_path, "no-such-command")


def test_process_left_behind_is_killed(tmp_path: Path) -> None:
    assert run(tmp_path, *WITH_CHILD, "0").returncode == 0
    assert child_was_killed(tmp_path)


def test_process_started_while_the_others_are_killed_is_killed_too() -> None:
    """The list of descendants, which is taken first, does not have it."""
    code = """
import itertools, os, subprocess
from harness import process
late = subprocess.Popen(["sleep", "60"]).pid
found = itertools.chain([[]], itertools.repeat([late]))
process.descendants = lambda root: next(found)
process._kill_descendants()
assert not os.path.exists(f"/proc/{late}")
"""
    subprocess.run([sys.executable, "-c", code], env=os.environ | {"PYTHONPATH": str(BENCHMARKS)}, check=True)


def test_time_limit_kills_all_processes(tmp_path: Path) -> None:
    execution = run(tmp_path, *WITH_CHILD, "60", seconds=1)
    assert (execution.returncode, execution.exceeded) == (-9, "TIMEOUT")
    assert 1 <= execution.seconds < 10
    assert child_was_killed(tmp_path)


@pytest.mark.parametrize("script", ['"$@" & "$@"; true', '(setsid "$@" &); "$@"'], ids=["children", "parent has ended"])
def test_memory_limit_counts_all_processes(tmp_path: Path, script: str) -> None:
    """Either of the two processes alone stays below the limit."""
    code = "import time; block = b'x' * 100 * 2**20; time.sleep(60)"
    execution = run(tmp_path, "sh", "-c", script, "sh", sys.executable, "-c", code, memory_gb=0.15)
    assert execution.exceeded == "MEMOUT"
    assert execution.peak_rss_mb > 150


def test_peak_memory_of_a_command_that_ends_before_it_is_sampled(tmp_path: Path) -> None:
    assert 100 < run(tmp_path, sys.executable, "-IS", "-c", "b'x' * 100 * 2**20").peak_rss_mb < 150


def test_peak_memory_is_that_of_the_largest_sample() -> None:
    code = """
import os, sys
from pathlib import Path
from harness import process
read, write = os.pipe()
sys.stdin = os.fdopen(read)
def sizes():
    yield 2**40
    os.close(write)  # there is no third sample
    yield 0
samples = sizes()
process.resident_bytes = lambda pids: next(samples)
assert process._supervise(["sleep", "60"], Path(os.devnull), 60, 2**11).peak_rss_mb == 2**20
"""
    subprocess.run([sys.executable, "-c", code], env=os.environ | {"PYTHONPATH": str(BENCHMARKS)}, check=True)


def test_stop_kills_all_processes(tmp_path: Path) -> None:
    stop = threading.Event()

    def stop_when_started() -> None:
        wait_until(lambda: child_was_started(tmp_path))
        stop.set()

    threading.Thread(target=stop_when_started).start()
    execution = run(tmp_path, *WITH_CHILD, "60", stop=stop)
    assert (execution.returncode, execution.exceeded) == (-9, None)
    assert child_was_killed(tmp_path)


@pytest.mark.parametrize("ending", [signal.SIGHUP, signal.SIGKILL])
def test_death_of_the_caller_kills_all_processes(tmp_path: Path, ending: signal.Signals) -> None:
    """Also if the signal goes to the whole process group of the caller, as when a terminal is closed."""
    code = f"""
import os, threading
from pathlib import Path
from harness.process import run_limited
here = Path({str(tmp_path)!r})
run_limited({[*WITH_CHILD, "60"]}, directory=here, log=here / "log", environment=os.environ, seconds=60, memory_gb=1,
            stop=threading.Event())
"""
    environment = os.environ | {"PYTHONPATH": str(BENCHMARKS)}
    caller = subprocess.Popen([sys.executable, "-c", code], env=environment, start_new_session=True)
    assert wait_until(lambda: child_was_started(tmp_path))
    assert not child_was_killed(tmp_path)
    os.killpg(caller.pid, ending)
    caller.wait()
    assert wait_until(lambda: child_was_killed(tmp_path))


def test_supervisor_that_cannot_adopt_processes_starts_nothing(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(ctypes, "CDLL", lambda name: SimpleNamespace(prctl=lambda *arguments: -1))
    monkeypatch.setattr(sys, "argv", ["process", str(tmp_path / "log"), "30", "1", "true"])
    with pytest.raises(OSError, match="cannot adopt"):
        process.main()
    assert not (tmp_path / "log").exists()


def test_process_that_has_just_ended_is_ignored() -> None:
    ended = subprocess.Popen(["true"])
    ended.wait()
    assert descendants(ended.pid) == []
    assert resident_bytes([ended.pid, os.getpid()]) == pytest.approx(resident_bytes([os.getpid()]), rel=0.1)


def test_reserved_address_space_is_not_resident() -> None:
    before = resident_bytes([os.getpid()])
    reserved = bytes(2**30)  # nothing is written to it
    assert resident_bytes([os.getpid()]) == pytest.approx(before, rel=0.1)
    del reserved


def test_child_of_another_thread_is_a_descendant() -> None:
    with ThreadPoolExecutor(1) as pool:
        child = pool.submit(subprocess.Popen, ["sleep", "60"]).result()
        assert child.pid in descendants(os.getpid())
        child.kill()
        child.wait()
