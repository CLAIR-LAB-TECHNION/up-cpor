# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs a command under a time limit and a memory limit (Linux)."""

from __future__ import annotations

import os
import signal
import subprocess
import threading
import time
from collections.abc import Mapping, Sequence
from contextlib import suppress
from dataclasses import dataclass
from pathlib import Path

POLL_SECONDS = 0.1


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
    """Run `command` in `directory` with its output in `log`.

    The memory of a command is the resident memory of its process and all descendants together, sampled every
    `POLL_SECONDS`. When a limit is reached or `stop` is set, the whole process group is killed. Processes the command
    leaves behind in its group are killed as well.
    """
    peak = 0
    exceeded = None
    start = time.monotonic()
    with log.open("wb") as output:
        process = subprocess.Popen(
            command,
            cwd=directory,
            env=environment,
            stdin=subprocess.DEVNULL,
            stdout=output,
            stderr=subprocess.STDOUT,
            start_new_session=True,
        )
    try:
        while exceeded is None and not stop.is_set():
            try:
                process.wait(POLL_SECONDS)
                break
            except subprocess.TimeoutExpired:
                peak = max(peak, _tree_rss(process.pid))
            if peak > memory_gb * 2**30:
                exceeded = "MEMOUT"
            elif time.monotonic() - start > seconds:
                exceeded = "TIMEOUT"
    finally:
        with suppress(ProcessLookupError):
            os.killpg(process.pid, signal.SIGKILL)
        process.wait()
    return Execution(process.returncode, time.monotonic() - start, peak / 2**20, exceeded)


def _tree_rss(root: int) -> int:
    """The resident memory in bytes of the process `root` and its descendants."""
    pages = 0
    pending = [root]
    while pending:
        process = Path(f"/proc/{pending.pop()}")
        try:
            pages += int((process / "statm").read_text().split()[1])
            for task in (process / "task").iterdir():
                pending += map(int, (task / "children").read_text().split())
        except (FileNotFoundError, ProcessLookupError):
            continue  # it has just ended
    return pages * os.sysconf("SC_PAGE_SIZE")
