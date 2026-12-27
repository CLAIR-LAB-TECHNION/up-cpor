# SPDX-License-Identifier: GPL-3.0-or-later
"""The examples of the README, run in the order in which they appear, on blocks2."""

import re
import shlex
import tomllib
from pathlib import Path
from pkgutil import resolve_name
from typing import Any

import pytest
from unified_planning.environment import get_environment

from harness.manifest import BENCHMARKS

ROOT = Path(__file__).parents[2]
README = (ROOT / "README.md").read_text()


def examples(language: str) -> list[str]:
    return re.findall(rf"^```{language}\n(.*?)^```", README, re.MULTILINE | re.DOTALL)


@pytest.fixture(autouse=True)
def in_the_folder_of_the_problem(monkeypatch):
    monkeypatch.chdir(BENCHMARKS / "problems" / "blocks2")


@pytest.mark.engines
def test_python_examples(monkeypatch):
    pytest.importorskip("up_fast_downward")
    monkeypatch.setattr(get_environment(), "credits_stream", None)  # it is the output of the first test that used it
    names: dict[str, Any] = {}
    for example in examples("python"):
        exec(example, names)
    assert names["action"] is not None
    assert names["result"].plan is not None


def test_commands(capsys):
    commands = [shlex.split(line) for example in examples("bash") for line in example.splitlines()]
    installed = tomllib.loads((ROOT / "pyproject.toml").read_text())["project"]["scripts"]
    ours = [command for command in commands if command[0] in installed]
    assert [resolve_name(installed[name])(arguments) for name, *arguments in ours] == [0, 0]
    assert "the goal is reached" in capsys.readouterr().out
