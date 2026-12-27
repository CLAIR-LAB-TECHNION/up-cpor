# SPDX-License-Identifier: GPL-3.0-or-later
"""The manifest and the problem folders agree."""

import tomllib
from pathlib import Path

BENCHMARKS = Path(__file__).resolve().parents[3] / "benchmarks"


def test_manifest_lists_every_problem_and_family_once() -> None:
    manifest = tomllib.loads((BENCHMARKS / "manifest.toml").read_text())
    problems = manifest["problem"]
    files = [entry[key] for entry in problems if "builder" not in entry for key in ("domain", "problem")]
    assert sorted(files) == sorted(str(path.relative_to(BENCHMARKS)) for path in BENCHMARKS.glob("*/*/*.pddl"))
    assert len({entry["name"] for entry in problems}) == len(problems)
    assert {entry["family"] for entry in problems} == set(manifest["domains"])
    assert all(entry["solvable"] for entry in problems if "SOLVED_SATISFICING" in entry["expected"])
