# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs a command under a time limit and a memory limit and leaves none of its processes behind (Linux).

`run_limited` starts this file as the supervisor of one command. The supervisor adopts what the command leaves behind,
so every process of the command stays its descendant, also one that has a session of its own. It kills them all when the
command has ended, at a limit, and when its standard input is closed. The latter also happens when the caller of
`run_limited` dies, however that comes about.
"""

from __future__ import annotations

import ctypes
import json
import os
import resource
import select
import signal
import subprocess
import sys
import threading
import time
from collections.abc import Iterable, Mapping, Sequence
from contextlib import suppress
from dataclasses import asdict, dataclass
from pathlib import Path

POLL_SECONDS = 0.1
PR_SET_CHILD_SUBREAPER = 36  # from linux/prctl.h


@dataclass(frozen=True)
class Execution:
    """How a command ended. `exceeded` is "TIMEOUT" or "MEMOUT" if it was killed at that limit."""

    returncode: int
    seconds: float
    peak_rss_mb: float
    exceeded: str | None


def run_limited(
    command: Sequence[str],
    *,
    directory: Path,
    log: Path,
    environment: Mapping[str, str],
    seconds: float,
    memory_gb: float,
    stop: threading.Event,
) -> Execution:
    """Run `command` in `directory` with its output in `log`, until it ends, reaches a limit or `stop` is set.

    The memory of a command is the resident memory of all its processes together, sampled every `POLL_SECONDS`. The peak
    is at least that of its largest process, also between two samples.
    """
    with subprocess.Popen(
        [sys.executable, __file__, str(log.resolve()), str(seconds), str(memory_gb), *command],
        cwd=directory,
        env=environment,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        start_new_session=True,
    ) as supervisor:
        assert supervisor.stdout is not None
        while not stop.is_set() and not select.select([supervisor.stdout], [], [], POLL_SECONDS)[0]:
            pass
        report, _ = supervisor.communicate()  # closes its standard input
    if supervisor.returncode != 0:
        raise subprocess.CalledProcessError(supervisor.returncode, command)
    return Execution(**json.loads(report))


def _supervise(command: Sequence[str], log: Path, seconds: float, memory_gb: float) -> Execution:
    """Run `command` as a child of this process."""
    if ctypes.CDLL(None).prctl(PR_SET_CHILD_SUBREAPER, 1) != 0:
        raise OSError("this process cannot adopt the descendants of its children")
    peak = 0
    exceeded = None
    start = time.monotonic()
    with log.open("wb") as output:
        process = subprocess.Popen(
            command, stdin=subprocess.DEVNULL, stdout=output, stderr=subprocess.STDOUT, start_new_session=True
        )
    try:
        while exceeded is None and not select.select([sys.stdin], [], [], 0)[0]:
            try:
                process.wait(POLL_SECONDS)
                break
            except subprocess.TimeoutExpired:
                peak = max(peak, resident_bytes(descendants(os.getpid())))
            if peak > memory_gb * 2**30:
                exceeded = "MEMOUT"
            elif time.monotonic() - start > seconds:
                exceeded = "TIMEOUT"
    finally:
        process.kill()
        process.wait()
        _kill_descendants()
    peak = max(peak, resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss * 2**10)
    return Execution(process.returncode, time.monotonic() - start, peak / 2**20, exceeded)


def _kill_descendants() -> None:
    """Kill all descendants of this process and wait for their end."""
    while True:
        for pid in descendants(os.getpid()):
            with suppress(ProcessLookupError):
                os.kill(pid, signal.SIGKILL)
        try:
            ended, _ = os.waitpid(-1, os.WNOHANG)
        except ChildProcessError:  # there are none
            return
        if not ended:
            time.sleep(0.001)


def descendants(root: int) -> list[int]:
    """The processes that `root` and its descendants started and that have not ended."""
    found: list[int] = []
    pending = [root]
    while pending:
        with suppress(FileNotFoundError, ProcessLookupError):  # it has just ended
            for task in Path(f"/proc/{pending.pop()}/task").iterdir():
                children = [int(pid) for pid in (task / "children").read_text().split()]
                found += children
                pending += children
    return found


def resident_bytes(pids: Iterable[int]) -> int:
    """The resident memory of the processes together."""
    pages = 0
    for pid in pids:
        with suppress(FileNotFoundError, ProcessLookupError):  # it has just ended
            pages += int(Path(f"/proc/{pid}/statm").read_text().split()[1])
    return pages * os.sysconf("SC_PAGE_SIZE")


def main() -> None:
    log, seconds, memory_gb, *command = sys.argv[1:]
    json.dump(asdict(_supervise(command, Path(log), float(seconds), float(memory_gb))), sys.stdout)


if __name__ == "__main__":
    main()
