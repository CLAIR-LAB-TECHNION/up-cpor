# SPDX-License-Identifier: GPL-3.0-or-later
"""Compares the plans that the installed planner finds on two platforms.

cd benchmarks; python -m harness.plan_hashes write FILE  # on each platform
python -m harness.plan_hashes compare FILE FILE
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
from collections.abc import Iterable
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from tempfile import TemporaryDirectory

from harness.manifest import BENCHMARKS, Problem, load_manifest
from harness.plan_graph import digest

SECONDS = 60
"""The time limit for a problem."""


def write(file: Path, problems: Iterable[Problem]) -> None:
    """Solve the problems for which a plan is expected, and write for each the hash of its plan, or the status."""
    expected = [problem for problem in problems if problem.parses and "SOLVED_SATISFICING" in problem.expected]
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        outcomes = list(pool.map(_outcome, expected))
    file.write_text(json.dumps({p.name: outcome for p, outcome in zip(expected, outcomes, strict=True)}, indent=1))


def _outcome(problem: Problem) -> str:
    with TemporaryDirectory() as folder:
        output = Path(folder) / "run.json"
        command = [sys.executable, "-m", "harness.run", *problem.source]
        command += ["--timeout", f"{SECONDS}", "--out", f"{output}"]
        subprocess.run(command, cwd=BENCHMARKS, check=True)
        run = json.loads(output.read_text())
    if run["status"] not in (*problem.expected, "TIMEOUT"):
        raise RuntimeError(f"{problem.name}: {run['status']} {run['error'] or ''}")
    return str(run["status"]) if run["plan"] is None else digest(run["plan"])


def compare(first: dict[str, str], second: dict[str, str]) -> list[str]:
    """The problems with different outcomes, and those that are in only one of the files.

    A problem that reached the time limit on either platform cannot be compared.
    """
    common = first.keys() & second.keys()
    different = {n for n in common if "TIMEOUT" not in (first[n], second[n]) and first[n] != second[n]}
    return sorted(different | (first.keys() ^ second.keys()))


def main() -> None:
    parser = argparse.ArgumentParser(description="Compare the plans found on two platforms.")
    commands = parser.add_subparsers(dest="command", required=True)
    writing = commands.add_parser("write", help="solve all problems and write the hashes of the plans")
    writing.add_argument("file", type=Path)
    comparing = commands.add_parser("compare", help="exit with status 1 if two files differ")
    comparing.add_argument("files", type=Path, nargs=2)
    arguments = parser.parse_args()
    if arguments.command == "write":
        write(arguments.file, load_manifest().values())
    else:
        first, second = (json.loads(file.read_text()) for file in arguments.files)
        timeouts = {name for found in (first, second) for name, outcome in found.items() if outcome == "TIMEOUT"}
        print(f"{len(first)} problems, not compared because of the time limit: {', '.join(sorted(timeouts)) or 'none'}")
        different = compare(first, second)
        if different:
            sys.exit(f"different or missing plans: {', '.join(different)}")
        late = [name for name, problem in load_manifest().items() if name in timeouts and problem.small]
        if late:
            sys.exit(f"these small problems reached the time limit: {', '.join(late)}")


if __name__ == "__main__":
    main()
