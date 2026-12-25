# SPDX-License-Identifier: GPL-3.0-or-later
import os
import signal
import subprocess
import sys
import threading
import time
from collections.abc import Callable
from pathlib import Path
from typing import Any

import pytest

from harness import process
from harness.process import Execution, descendants, resident_bytes, run_limited

# Starts a child in a session of its own, writes its process number to the file `child`, and sleeps for {seconds}.
WITH_CHILD = """
import subprocess, time
child = subprocess.Popen(["sleep", "60"], start_new_session=True)
open("child", "w").write(str(child.pid))
time.sleep({seconds})
"""


def run(code: str, directory: Path, python: str = sys.executable, **limits: Any) -> Execution:
    options: dict[str, Any] = {"seconds": 30, "memory_gb": 1, "stop": threading.Event()} | limits
    command = [python, "-c", code]
    return run_limited(command, directory=directory, log=directory / "log", environment=os.environ, **options)


def has_ended(pid: int) -> bool:
    try:
        state = Path(f"/proc/{pid}/stat").read_text().rpartition(")")[2].split()[0]
    except (FileNotFoundError, ProcessLookupError):
        return True
    return state in "XZ"  # dead, or waiting for its parent to notice


def child_was_killed(directory: Path) -> bool:
    return has_ended(int((directory / "child").read_text()))


def test_command_that_ends(tmp_path: Path) -> None:
    execution = run("import sys; print('out'); print('err', file=sys.stderr); sys.exit(3)", tmp_path)
    assert (execution.returncode, execution.exceeded) == (3, None)
    assert sorted((tmp_path / "log").read_text().split()) == ["err", "out"]


def test_command_that_does_not_exist(tmp_path: Path) -> None:
    with pytest.raises(subprocess.CalledProcessError):
        run("", tmp_path, python="no-such-command")


def test_process_left_behind_is_killed(tmp_path: Path) -> None:
    assert run(WITH_CHILD.format(seconds=0), tmp_path).returncode == 0
    assert child_was_killed(tmp_path)


def test_time_limit_kills_all_processes(tmp_path: Path) -> None:
    execution = run(WITH_CHILD.format(seconds=60), tmp_path, seconds=1)
    assert (execution.returncode, execution.exceeded) == (-9, "TIMEOUT")
    assert 1 <= execution.seconds < 10
    assert child_was_killed(tmp_path)


def test_memory_limit_counts_a_process_whose_parent_has_ended(tmp_path: Path) -> None:
    grandchild = "import time; block = b'x' * 200 * 2**20; time.sleep(60)"
    child = f"import subprocess, sys; subprocess.Popen([sys.executable, '-c', {grandchild!r}], start_new_session=True)"
    code = f"import subprocess, sys, time; subprocess.run([sys.executable, '-c', {child!r}]); time.sleep(60)"
    execution = run(code, tmp_path, memory_gb=0.15)
    assert execution.exceeded == "MEMOUT"
    assert execution.peak_rss_mb > 150


def test_stop_kills_all_processes(tmp_path: Path) -> None:
    stop = threading.Event()
    timer = threading.Timer(1, stop.set)
    timer.start()
    execution = run(WITH_CHILD.format(seconds=60), tmp_path, stop=stop)
    assert (execution.returncode, execution.exceeded) == (-9, None)
    assert child_was_killed(tmp_path)


@pytest.mark.parametrize("ending", [signal.SIGHUP, signal.SIGKILL])
def test_death_of_the_caller_kills_all_processes(tmp_path: Path, ending: signal.Signals) -> None:
    code = f"""
import os, sys, threading
from pathlib import Path
from harness.process import run_limited
here, command = Path({str(tmp_path)!r}), [sys.executable, "-c", {WITH_CHILD.format(seconds=60)!r}]
run_limited(command, directory=here, log=here / "log", environment=os.environ, seconds=60, memory_gb=1,
            stop=threading.Event())
"""
    benchmarks = Path(process.__file__).parent.parent
    caller = subprocess.Popen([sys.executable, "-c", code], env={**os.environ, "PYTHONPATH": str(benchmarks)})
    assert wait_until(lambda: (tmp_path / "child").exists() and (tmp_path / "child").read_text() != "")
    assert not child_was_killed(tmp_path)
    caller.send_signal(ending)
    caller.wait()
    assert wait_until(lambda: child_was_killed(tmp_path))


def wait_until(condition: Callable[[], bool]) -> bool:
    deadline = time.monotonic() + 10
    while not condition() and time.monotonic() < deadline:
        time.sleep(0.01)
    return condition()


def test_process_that_has_just_ended_is_ignored() -> None:
    ended = subprocess.Popen(["true"])
    ended.wait()
    assert descendants(ended.pid) == []
    assert resident_bytes([ended.pid, os.getpid()]) == pytest.approx(resident_bytes([os.getpid()]), rel=0.1)
