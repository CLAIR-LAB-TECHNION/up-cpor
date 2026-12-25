# SPDX-License-Identifier: GPL-3.0-or-later
import os
import sys
import threading
import time
from pathlib import Path
from typing import Any

from harness.process import Execution, run_limited

# Starts a child that writes its process number to the file `child` and sleeps.
WITH_CHILD = """
import subprocess, time
child = subprocess.Popen(["sleep", "60"])
open("child", "w").write(str(child.pid))
"""


def run(code: str, directory: Path, **limits: Any) -> Execution:
    options: dict[str, Any] = {"seconds": 30, "memory_gb": 1, "stop": threading.Event()} | limits
    command = [sys.executable, "-c", code]
    return run_limited(command, directory=directory, log=directory / "log", environment=os.environ, **options)


def has_ended(pid: int) -> bool:
    try:
        state = Path(f"/proc/{pid}/stat").read_text().rpartition(")")[2].split()[0]
    except (FileNotFoundError, ProcessLookupError):
        return True
    return state in "XZ"  # dead, or waiting for its parent to notice


def assert_child_was_killed(directory: Path) -> None:
    child = int((directory / "child").read_text())
    deadline = time.monotonic() + 10
    while not has_ended(child) and time.monotonic() < deadline:
        time.sleep(0.01)
    assert has_ended(child)


def test_command_that_ends(tmp_path: Path) -> None:
    execution = run("import sys; print('out'); print('err', file=sys.stderr); sys.exit(3)", tmp_path)
    assert (execution.returncode, execution.exceeded) == (3, None)
    assert sorted((tmp_path / "log").read_text().split()) == ["err", "out"]


def test_process_left_behind_is_killed(tmp_path: Path) -> None:
    assert run(WITH_CHILD, tmp_path).returncode == 0
    assert_child_was_killed(tmp_path)


def test_time_limit_kills_the_group(tmp_path: Path) -> None:
    execution = run(WITH_CHILD + "time.sleep(60)", tmp_path, seconds=1)
    assert execution.exceeded == "TIMEOUT"
    assert 1 <= execution.seconds < 10
    assert_child_was_killed(tmp_path)


def test_memory_limit_counts_descendants(tmp_path: Path) -> None:
    child = "import time; block = b'x' * 200 * 2**20; time.sleep(60)"
    execution = run(
        f"import subprocess, sys; subprocess.run([sys.executable, '-c', {child!r}])", tmp_path, memory_gb=0.15
    )
    assert execution.exceeded == "MEMOUT"
    assert execution.peak_rss_mb > 150


def test_stop_kills_the_group(tmp_path: Path) -> None:
    stop = threading.Event()
    timer = threading.Timer(1, stop.set)
    timer.start()
    execution = run(WITH_CHILD + "time.sleep(60)", tmp_path, stop=stop)
    assert (execution.returncode, execution.exceeded) == (-9, None)
    assert_child_was_killed(tmp_path)
