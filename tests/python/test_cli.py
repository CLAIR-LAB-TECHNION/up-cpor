# SPDX-License-Identifier: GPL-3.0-or-later
"""The command `up-cpor-run`."""

import json
import logging

import pytest
from unified_planning.engines import PlanGenerationResultStatus as Status

from up_cpor import cli
from up_cpor.cli import main
from up_cpor.engine import ActionSelectionError, SDRImpl

DOMAIN = """(define (domain rooms) (:requirements :strips :typing :contingent) (:types room)
 (:predicates (in ?r - room) (found))
 (:action look :parameters (?r - room) :precondition () :observe (not (in ?r)))
 (:action fetch :parameters (?r - room) :precondition (in ?r) :effect (found)))"""
PROBLEM = """(define (problem rooms) (:domain rooms) (:objects a b - room)
 (:init (oneof (in a) (in b))) (:goal {goal}))"""


@pytest.fixture
def files(tmp_path):
    (tmp_path / "domain.pddl").write_text(DOMAIN)
    for name, goal in (("found", "(found)"), ("both", "(and (in a) (in b))")):
        (tmp_path / f"{name}.pddl").write_text(PROBLEM.format(goal=goal))
    return lambda problem: [str(tmp_path / "domain.pddl"), str(tmp_path / f"{problem}.pddl")]


def test_offline(files, capsys):
    assert main(files("found")) == 0
    output = capsys.readouterr().out
    for part in ("look", "fetch(a)", "fetch(b)", "0 -> 1 if ", "SOLVED_SATISFICING", "\nnodes: 3\n"):
        assert part in output


def test_online(files, capsys):
    rooms = []
    for seed in ([], *(["--world-seed", str(seed)] for seed in range(5))):
        assert main([*files("found"), "--online", *seed]) == 0
        look, fetch, *metrics, last = capsys.readouterr().out.splitlines()
        assert last == "the goal is reached"
        assert "facts: 3" in metrics
        room = fetch[len("fetch(") : -1]
        assert look in {f"look({r}) -> in({r}): {'true' if r == room else 'false'}" for r in "ab"}
        rooms.append(room)
    assert set(rooms) == {"a", "b"}
    assert rooms[0] == rooms[1]


@pytest.mark.parametrize("mode", [[], ["--online"]])
@pytest.mark.parametrize(
    ("problem", "options", "message"),
    [("both", [], "UNSOLVABLE_INCOMPLETELY: planning"), ("found", ["--timeout", "0"], "TIMEOUT: grounding")],
)
def test_failure(files, capsys, mode, problem, options, message):
    assert main([*files(problem), *mode, *options]) == 1
    assert message in capsys.readouterr().out


def test_the_time_limit_online_is_for_every_action(files, capsys, monkeypatch):
    """What was executed before it was reached is still printed."""
    limits = []

    class Slow(SDRImpl):
        def get_action(self):
            limits.append(self.timeout)
            if len(limits) == 2:
                raise ActionSelectionError(Status.TIMEOUT, "planning", "the time limit was reached")
            return super().get_action()

    monkeypatch.setattr(cli, "SDRImpl", Slow)
    assert main([*files("found"), "--online", "--timeout", "60"]) == 1
    assert limits == [60, 60]
    look, end = capsys.readouterr().out.splitlines()
    assert look.startswith("look(")
    assert end == "TIMEOUT: planning ended: the time limit was reached"


def test_files_that_cannot_be_read(files, tmp_path, capsys):
    _, problem = files("found")
    for wrong in (str(tmp_path / "missing.pddl"), problem):
        with pytest.raises(SystemExit) as end:
            main([wrong, problem])
        assert end.value.code == 2
        assert "error: the problem cannot be read: " in capsys.readouterr().err


@pytest.mark.parametrize("mode", [[], ["--online"]])
def test_options(files, tmp_path, capsys, caplog, monkeypatch, mode):
    """The logger reports to the error stream, but only if it is asked to."""
    caplog.set_level(logging.NOTSET, "up_cpor")  # which the command changes
    monkeypatch.setattr(logging.root, "handlers", [])  # pytest has some, and then the command adds none
    assert main([*files("found"), *mode]) == 0
    assert capsys.readouterr().err == ""
    options = ["--random-seed", "2", "--sample-size", "1", "--sampler", "diverse", "--verbosity", "1"]
    assert main([*files("found"), *mode, *options, "--trace-path", str(tmp_path / "trace"), "--timeout", "60"]) == 0
    events = [json.loads(line) for line in (tmp_path / "trace").read_text().splitlines()]
    assert next(event["worlds"] for event in events if event["event"] == "plan") == 1
    assert capsys.readouterr().err.startswith("plan {'worlds': 1,")
    with pytest.raises(SystemExit) as end:
        main([*files("found"), *mode, "--sample-size", "0"])
    assert end.value.code == 2
    assert "sample_size must be a positive integer" in capsys.readouterr().err
