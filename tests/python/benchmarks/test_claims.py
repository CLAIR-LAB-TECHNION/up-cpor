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

from harness.claims import _start_time, claimed
from harness.manifest import BENCHMARKS


def leave_claim(folder: Path, number: int = 0, **owner: Any) -> None:
    """A claim of a driver that did not release it. There is no process with its number on this machine."""
    (folder / f"claim-{number}").mkdir(parents=True)
    content = {
        "host": "elsewhere",
        "pid": 2**22 + 1,
        "started": "1",
        "slurm_job": ["cluster", "7"],
        "slurm_restarts": 0,
    }
    (folder / f"claim-{number}" / "owner.json").write_text(json.dumps(content | owner))


def can_claim(folder: Path, **options: bool) -> bool:
    with claimed(folder, **options) as mine:
        return mine


def test_job_is_held_until_it_is_released(tmp_path: Path) -> None:
    with claimed(tmp_path / "job") as mine:
        assert mine
        memory = bytes(2**28)  # that this process changes does not matter
        assert not can_claim(tmp_path / "job")
        assert not can_claim(tmp_path / "job")  # that somebody else asked for it does not release it
        del memory
    assert can_claim(tmp_path / "job")


def test_job_is_released_after_an_error(tmp_path: Path) -> None:
    with pytest.raises(ZeroDivisionError), claimed(tmp_path / "job"):
        _ = 1 / 0
    assert can_claim(tmp_path / "job")


def test_only_one_of_many_gets_a_job(tmp_path: Path) -> None:
    leave_claim(tmp_path, host=platform.node())
    together, done = (Barrier(8, timeout=20) for _ in range(2))  # an error in one thread must not block the others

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


@pytest.mark.parametrize(
    ("cluster", "job", "restarts", "expected"),
    [("one", "7", "10", True), ("one", "7", "2", False), ("one", "8", "10", False), ("two", "7", "10", False)],
)
def test_restarted_slurm_job_supersedes_its_own_claims(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, cluster: str, job: str, restarts: str, expected: bool
) -> None:
    monkeypatch.setenv("SLURM_CLUSTER_NAME", cluster)
    monkeypatch.setenv("SLURM_JOB_ID", job)
    monkeypatch.setenv("SLURM_RESTART_COUNT", restarts)
    leave_claim(tmp_path, slurm_job=["one", "7"], slurm_restarts=2)
    assert can_claim(tmp_path) == expected


@pytest.mark.parametrize("owner", [None, ""])
def test_claim_without_an_owner_is_being_made(tmp_path: Path, owner: str | None) -> None:
    (tmp_path / "claim-0").mkdir()
    if owner is not None:
        (tmp_path / "claim-0" / "owner.json").write_text(owner)
    assert not can_claim(tmp_path)


def test_superseded_claims_do_not_matter_any_more(tmp_path: Path) -> None:
    leave_claim(tmp_path)
    leave_claim(tmp_path, number=1)
    assert not can_claim(tmp_path)
    with claimed(tmp_path, supersede=True) as mine:
        assert mine
        assert not can_claim(tmp_path)
    assert can_claim(tmp_path)


def test_start_of_a_process(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    """It is the field 22, and field 2 is the name, which can contain anything."""
    fields = ["1", "(a) b)", *map(str, range(3, 53))]
    monkeypatch.setattr(Path, "read_text", lambda path: " ".join(fields))
    assert _start_time(1) == "22"


def test_process_that_ends_while_it_is_looked_at_has_no_start(monkeypatch: pytest.MonkeyPatch) -> None:
    def read_text(path: Path) -> str:
        raise ProcessLookupError

    monkeypatch.setattr(Path, "read_text", read_text)
    assert _start_time(1) is None
