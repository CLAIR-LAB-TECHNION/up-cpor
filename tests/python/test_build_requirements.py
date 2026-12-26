# SPDX-License-Identifier: GPL-3.0-or-later
"""pyproject.toml pins the tools that build a wheel, and uv.lock those that build for the tests."""

import re
import tomllib
from pathlib import Path

ROOT = Path(__file__).parents[2]


def test_wheels_are_built_with_the_tools_that_build_for_the_tests():
    project = tomllib.loads((ROOT / "pyproject.toml").read_text())
    ninja = "ninja" + project["tool"]["scikit-build"]["ninja"]["version"]
    requirements = [*project["build-system"]["requires"], ninja]
    pinned = dict(re.split("==| @ .*@", requirement) for requirement in requirements)
    packages = tomllib.loads((ROOT / "uv.lock").read_text())["package"]
    locked = {package["name"]: package["source"].get("git", package["version"]).split("#")[-1] for package in packages}
    common = pinned.keys() & locked.keys()
    assert common >= {"pybind11", "ninja"}
    assert {name: pinned[name] for name in common} == {name: locked[name] for name in common}
