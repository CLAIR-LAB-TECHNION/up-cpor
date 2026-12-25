# SPDX-License-Identifier: GPL-3.0-or-later
"""The examples of the README, run in the order in which they appear, on blocks2."""

import re
import shlex
from pathlib import Path
from typing import Any

import pytest

from harness.manifest import BENCHMARKS
from up_cpor import cli

README = (Path(__file__).parents[2] / "README.md").read_text()


def examples(language: str) -> list[str]:
    return re.findall(rf"^```{language}\n(.*?)^```", README, re.MULTILINE | re.DOTALL)


@pytest.fixture(autouse=True)
def in_the_folder_of_the_problem(monkeypatch):
    monkeypatch.chdir(BENCHMARKS / "problems" / "blocks2")


@pytest.mark.engines
def test_python_examples():
    pytest.importorskip("up_fast_downward")
    names: dict[str, Any] = {}
    for example in examples("python"):
        exec(example, names)
    assert names["action"] is not None
    assert names["result"].plan is not None


def test_commands(capsys):
    commands = [shlex.split(line) for example in examples("bash") for line in example.splitlines()]
    arguments = [command[1:] for command in commands if command[0] == "up-cpor-run"]
    assert [cli.main(given) for given in arguments] == [0, 0]
    assert "the goal is reached" in capsys.readouterr().out
