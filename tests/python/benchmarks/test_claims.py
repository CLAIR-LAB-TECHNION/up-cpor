# SPDX-License-Identifier: GPL-3.0-or-later
import json
import os
import platform
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from threading import Barrier
from typing import Any

import pytest

from harness.claims import claimed
from harness.manifest import BENCHMARKS


def leave_claim(folder: Path, **owner: Any) -> None:
    """A claim of a driver that did not release it."""
    (folder / "claim-0").mkdir(parents=True)
    content = {"host": "elsewhere", "pid": 1, "started": "1", "slurm_job": ["cluster", "7"], "slurm_restarts": 0}
    (folder / "claim-0" / "owner.json").write_text(json.dumps(content | owner))


def can_claim(folder: Path, **options: bool) -> bool:
    with claimed(folder, **options) as mine:
        return mine


def test_job_is_held_until_it_is_released(tmp_path: Path) -> None:
    with claimed(tmp_path / "job") as mine:
        assert mine
        memory = bytes(2**28)  # that this process changes does not matter
        assert not can_claim(tmp_path / "job")
        del memory
    assert can_claim(tmp_path / "job")


def test_only_one_of_many_gets_a_job(tmp_path: Path) -> None:
    leave_claim(tmp_path, host=platform.node(), pid=2**22 + 1)
    together, done = Barrier(8), Barrier(8)

    def attempt(_: int) -> bool:
        together.wait()
        with claimed(tmp_path) as mine:
            done.wait()
            return mine

    with ThreadPoolExecutor(8) as pool:
        assert sum(pool.map(attempt, range(8))) == 1


def test_claim_of_a_process_that_ended_is_superseded(tmp_path: Path) -> None:
    code = """
import os
from pathlib import Path
from harness.claims import claimed
with claimed(Path()):
    os._exit(0)
"""
    environment = os.environ | {"PYTHONPATH": str(BENCHMARKS)}
    subprocess.run([sys.executable, "-c", code], cwd=tmp_path, env=environment, check=True)
    assert [path.name for path in (tmp_path / "claim-0").iterdir()] == ["owner.json"]
    assert can_claim(tmp_path)


def test_later_process_with_the_number_of_the_owner_does_not_hold_its_claim(tmp_path: Path) -> None:
    leave_claim(tmp_path, host=platform.node(), pid=os.getpid(), started="1")
    assert can_claim(tmp_path)


@pytest.mark.parametrize(("job", "restarts", "expected"), [("7", "1", True), ("7", "0", False), ("8", "1", False)])
def test_restarted_slurm_job_supersedes_its_own_claims(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, job: str, restarts: str, expected: bool
) -> None:
    monkeypatch.setenv("SLURM_CLUSTER_NAME", "cluster")
    monkeypatch.setenv("SLURM_JOB_ID", job)
    monkeypatch.setenv("SLURM_RESTART_COUNT", restarts)
    leave_claim(tmp_path)
    assert can_claim(tmp_path) == expected


def test_claim_without_an_owner_is_being_made(tmp_path: Path) -> None:
    (tmp_path / "claim-0").mkdir()
    assert not can_claim(tmp_path)
    assert can_claim(tmp_path, supersede=True)
