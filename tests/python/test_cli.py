# SPDX-License-Identifier: GPL-3.0-or-later
"""The command `up-cpor-run`."""

import json
import logging
import re
import sys
from unittest.mock import ANY, MagicMock, Mock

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
    for name, goal in (("found", "(found)"), ("both", "(and (in a) (in b))"), ("nothing", "(not (found))")):
        (tmp_path / f"{name}.pddl").write_text(PROBLEM.format(goal=goal))
    return lambda problem: [str(tmp_path / "domain.pddl"), str(tmp_path / f"{problem}.pddl")]


def test_offline(files, capsys, monkeypatch):
    monkeypatch.setattr(sys, "argv", ["up-cpor-run", *files("found")])
    assert main() == 0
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


def test_a_goal_that_holds_initially(files, capsys):
    assert main(files("nothing")) == 0
    assert "\nSOLVED_SATISFICING: a plan with 0 nodes" in capsys.readouterr().out
    assert main([*files("nothing"), "--online"]) == 0
    assert "->" not in capsys.readouterr().out


@pytest.mark.parametrize("mode", [[], ["--online"]])
@pytest.mark.parametrize(
    ("problem", "options", "message"),
    [
        ("both", [], "UNSOLVABLE_INCOMPLETELY: planning"),
        ("found", ["--timeout", "0"], "TIMEOUT: grounding"),
        ("found", ["--trace-path", "/no folder/trace"], "INTERNAL_ERROR: grounding"),
    ],
)
def test_failure(files, capsys, mode, problem, options, message):
    assert main([*files(problem), *mode, *options]) == 1
    output = capsys.readouterr().out
    assert message in output
    assert ("\nstage: " in output) == (not mode)


def test_a_solve_without_metrics(files, capsys, monkeypatch):
    monkeypatch.setattr("up_cpor.engine._Work", Mock(side_effect=MemoryError))
    assert main(files("found")) == 1
    assert capsys.readouterr().out == "MEMOUT: the memory is exhausted\n"


@pytest.mark.parametrize("calls", [2, 3], ids=["update", "get_action"])
def test_the_time_limit_online_is_for_every_call(files, capsys, monkeypatch, calls):
    """What was executed before it was reached is still printed."""
    limits = []

    class Slow(SDRImpl):
        def call(self, function, *arguments):
            limits.append(self.timeout)
            if len(limits) == calls:
                raise ActionSelectionError(Status.TIMEOUT, "planning", "the time limit was reached")
            return function(*arguments)

        def get_action(self):
            return self.call(super().get_action)

        def update(self, observation):
            self.call(super().update, observation)

    monkeypatch.setattr(cli, "SDRImpl", Slow)
    assert main([*files("found"), "--online", "--timeout", "60"]) == 1
    assert limits == [60] * calls
    look, end = capsys.readouterr().out.splitlines()
    assert look.startswith("look(")
    assert end == "TIMEOUT: planning ended: the time limit was reached"


def test_the_help_has_the_defaults(capsys):
    with pytest.raises(SystemExit) as end:
        main(["--help"])
    assert end.value.code == 0
    assert re.findall(r"by\s+default\s+(\w+)", capsys.readouterr().out) == ["0", "2", "random", "0", "None"]


def test_files_that_cannot_be_read(files, tmp_path, capsys):
    _, problem = files("found")
    for wrong in (str(tmp_path / "missing.pddl"), problem):
        with pytest.raises(SystemExit) as end:
            main([wrong, problem])
        assert end.value.code == 2
        [*_, error] = capsys.readouterr().err.splitlines()
        assert re.search(r"error: the problem cannot be read: \w+: .+", error)


@pytest.mark.parametrize(
    ("options", "timeout", "world_seed", "parameters"),
    [
        ([], None, 0, [0, 2, "random", 0, None]),
        (["--timeout", "0.04", "--world-seed", "3"], 0.04, 3, [0, 2, "random", 0, None]),
        (
            [
                *("--timeout", "1000000000", "--world-seed", str(2**64 - 1), "--random-seed", str(2**64 - 2)),
                *("--sample-size", str(2**31 - 1), "--sampler", "diverse", "--trace-path", "file"),
            ],
            *(10**9, 2**64 - 1, [2**64 - 2, 2**31 - 1, "diverse", 0, "file"]),
        ),
    ],
)
def test_every_option_reaches_what_it_is_for(files, monkeypatch, options, timeout, world_seed, parameters):
    given = dict(zip(("random_seed", "sample_size", "sampler", "verbosity", "trace_path"), parameters, strict=True))
    offline, online, simulator = Mock(), MagicMock(), Mock()
    for name, engine in (("CPORImpl", offline), ("SDRImpl", online), ("SDRSimulator", simulator)):
        monkeypatch.setattr(cli, name, engine)
    online.return_value.__enter__.return_value.get_action.return_value = None
    offline.return_value.solve.return_value = Mock(log_messages=[], metrics={})
    main([*files("found"), *options])
    main([*files("found"), "--online", *options])
    offline.assert_called_once_with(**given)
    offline.return_value.solve.assert_called_once_with(ANY, timeout=timeout)
    online.assert_called_once_with(ANY, timeout=timeout, **given)
    simulator.assert_called_once_with(ANY, world_seed)


@pytest.mark.parametrize("mode", [[], ["--online"]])
def test_options(files, tmp_path, capsys, caplog, monkeypatch, mode):
    """The logger reports to the error stream, but only if it is asked to."""
    caplog.set_level(logging.NOTSET, "up_cpor")  # which the command changes
    monkeypatch.setattr(logging.root, "handlers", [])  # pytest has some, and then the command adds none
    assert main([*files("found"), *mode]) == 0
    assert capsys.readouterr().err == ""
    options = ["--random-seed", "2", "--sample-size", "1", "--sampler", "diverse", "--verbosity", "3"]
    assert main([*files("found"), *mode, *options, "--trace-path", str(tmp_path / "trace"), "--timeout", "60"]) == 0
    events = [json.loads(line) for line in (tmp_path / "trace").read_text().splitlines()]
    assert next(event["worlds"] for event in events if event["event"] == "plan") == 1
    reports = capsys.readouterr().err.splitlines()
    assert {"plan", "entails"} <= {report.split()[0] for report in reports}


@pytest.mark.parametrize(
    ("options", "name"),
    [
        (["--sample-size", "0"], "sample_size"),
        (["--sampler", "best"], "sampler"),
        (["--timeout", "-1"], "timeout"),
        (["--online", "--sample-size", "0"], "sample_size"),
        (["--online", "--sampler", "best"], "sampler"),
        (["--online", "--timeout", "-1"], "timeout"),
        (["--online", "--world-seed", "-1"], "random_seed"),
    ],
)
def test_wrong_options(files, capsys, options, name):
    with pytest.raises(SystemExit) as end:
        main([*files("found"), *options])
    assert end.value.code == 2
    assert f"error: {name} must be " in capsys.readouterr().err
