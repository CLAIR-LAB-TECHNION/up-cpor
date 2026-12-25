# SPDX-License-Identifier: GPL-3.0-or-later
import os
import subprocess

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
