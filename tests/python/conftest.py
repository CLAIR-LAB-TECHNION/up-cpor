# SPDX-License-Identifier: GPL-3.0-or-later
import os
import subprocess
import sys
from collections.abc import Callable

import pytest


def count_children() -> int:
    """Zombies and the process that lists them included. That one hangs if a sanitizer is preloaded into it."""
    ps = subprocess.run(["ps", "-A", "-o", "ppid="], env={}, capture_output=True, text=True, check=True)
    return ps.stdout.split().count(str(os.getpid()))


@pytest.fixture
def leaves_no_child():
    before = count_children()
    yield
    assert count_children() == before


LIMIT_MEMORY = """
import resource
def limit_memory(more):
    used = int(open("/proc/self/statm").read().split()[0]) * resource.getpagesize()
    resource.setrlimit(resource.RLIMIT_AS, (used + more, used + more))
"""


@pytest.fixture
def output_of() -> Callable[[str], str]:
    """Runs a script in a process of its own and returns what it prints. By `limit_memory(more)` the script limits its
    memory to what it uses at that moment and `more` bytes."""
    if sys.platform == "darwin" or "libasan" in os.environ.get("LD_PRELOAD", ""):
        pytest.skip("macOS does not limit the address space, and the address sanitizer has its own way to fail")
    environment = {**os.environ, "PYTHONPATH": os.pathsep.join(sys.path)}
    environment.pop("COVERAGE_PROCESS_CONFIG", None)  # the measurement needs memory too

    def run(script: str) -> str:
        command = [sys.executable, "-c", LIMIT_MEMORY + script]
        ended = subprocess.run(command, env=environment, capture_output=True, text=True)
        assert ended.returncode == 0, ended.stderr
        return ended.stdout

    return run
