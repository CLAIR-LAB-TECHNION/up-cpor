# SPDX-License-Identifier: GPL-3.0-or-later
"""Lets several drivers, on several machines with a common file system, share a set of jobs.

A driver claims a job by creating the directory `claim-0` in the folder of the job, which is atomic also on NFS. A claim
that was released, or whose owner has ended, is never removed; it is superseded by `claim-1`, and so on, so two drivers
cannot take it over at the same time.
"""

from __future__ import annotations

import itertools
import json
import os
from collections.abc import Iterator
from contextlib import contextmanager
from pathlib import Path
from typing import Any


@contextmanager
def claimed(folder: Path, *, supersede: bool = False) -> Iterator[bool]:
    """Hold the job in `folder` during the context. The value is false if its last claim may belong to a running driver.

    `supersede` disregards all earlier claims.
    """
    directory = _claim(folder, supersede)
    try:
        yield directory is not None
    finally:
        if directory is not None:
            (directory / "released").touch()


def _claim(folder: Path, supersede: bool) -> Path | None:
    me = _this_driver()
    for generation in itertools.count():
        directory = folder / f"claim-{generation}"
        try:
            directory.mkdir(parents=True)
        except FileExistsError:
            is_superseded = (folder / f"claim-{generation + 1}").exists()
            if not (supersede or is_superseded or _is_free(directory, me)):
                break
        else:
            (directory / "owner.json").write_text(json.dumps(me))
            return directory
    return None


def _this_driver() -> dict[str, Any]:
    environment = os.environ
    return {
        "host": os.uname().nodename,
        "pid": os.getpid(),
        "started": _start_time(os.getpid()),
        "slurm_job": [environment.get("SLURM_CLUSTER_NAME"), environment.get("SLURM_JOB_ID")],
        "slurm_restarts": int(environment.get("SLURM_RESTART_COUNT", "0")),
    }


def _is_free(directory: Path, me: dict[str, Any]) -> bool:
    """Whether a claim was released or its owner is known to have ended.

    That is known of a process on this machine, and of an earlier start of the Slurm job this process belongs to.
    """
    if (directory / "released").exists():
        return True
    try:
        owner = json.loads((directory / "owner.json").read_text())
    except (FileNotFoundError, json.JSONDecodeError):
        return False  # the claim is being made
    if owner["host"] == me["host"]:
        return bool(_start_time(owner["pid"]) != owner["started"])
    return bool(owner["slurm_job"] == me["slurm_job"] and owner["slurm_restarts"] < me["slurm_restarts"])


def _start_time(pid: int) -> str | None:
    """When the process started, which tells it from a later one with the same number; None if there is none."""
    try:
        status = Path(f"/proc/{pid}/stat").read_text()
    except (FileNotFoundError, ProcessLookupError):  # the latter if it ends while the file is read
        return None
    return status.rpartition(")")[2].split()[19]
