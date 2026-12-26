# SPDX-License-Identifier: GPL-3.0-or-later
"""The command `up-cpor-run`: solves a problem given as PDDL files, offline or online in a simulated environment."""

import argparse
import logging
from collections.abc import Mapping, Sequence
from dataclasses import fields
from typing import Any

from unified_planning.exceptions import UPUsageError
from unified_planning.io import PDDLReader
from unified_planning.model import Problem

from up_cpor.engine import ActionSelectionError, CPORImpl, Parameters, SDRImpl
from up_cpor.simulator import SDRSimulator


def main(arguments: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="up-cpor-run", description="Solve a contingent or conformant problem.")
    parser.add_argument("domain", help="PDDL domain file")
    parser.add_argument("problem", help="PDDL problem file")
    parser.add_argument("--timeout", type=float, help="time limit in seconds, for every action if --online")
    parser.add_argument("--online", action="store_true", help="act step by step instead of making a complete plan")
    parser.add_argument("--world-seed", type=int, default=0, help="selects the initial state for --online")
    for parameter in fields(Parameters):
        kind = str if parameter.default is None else type(parameter.default)
        flag = f"--{parameter.name.replace('_', '-')}"
        parser.add_argument(flag, type=kind, default=parameter.default, help=f"by default {parameter.default}")
    options = parser.parse_args(arguments)
    if options.verbosity:
        logging.basicConfig(format="%(message)s")
        logging.getLogger("up_cpor").setLevel(logging.DEBUG)

    parameters = {parameter.name: getattr(options, parameter.name) for parameter in fields(Parameters)}
    try:
        problem = PDDLReader().parse_problem(options.domain, options.problem)
    except Exception as error:  # what the reader raises for a wrong file has no common type
        parser.error(f"the problem cannot be read: {type(error).__name__}: {error}")
    try:
        if options.online:
            return _act(problem, options.world_seed, parameters | {"timeout": options.timeout})
        return _solve(problem, options.timeout, parameters)
    except UPUsageError as error:
        parser.error(str(error))


def _solve(problem: Problem, timeout: float | None, parameters: Mapping[str, Any]) -> int:
    result = CPORImpl(**parameters).solve(problem, timeout=timeout)
    if result.plan is not None:
        print(result.plan)
    for message in result.log_messages or []:
        print(f"{result.status.name}: {message.message}")
    _print_metrics(result.metrics or {})
    return 0 if result.plan is not None else 1


def _act(problem: Problem, world_seed: int, parameters: Mapping[str, Any]) -> int:
    try:
        with SDRImpl(problem, **parameters) as planner:
            environment = SDRSimulator(problem, world_seed)
            while (action := planner.get_action()) is not None:
                observation = environment.apply(action)
                print(action, *(f"-> {fluent}: {value}" for fluent, value in observation.items()))
                planner.update(observation)
            _print_metrics(planner.metrics)
    except ActionSelectionError as error:
        print(error)
        return 1
    print("the goal is reached")
    return 0


def _print_metrics(metrics: Mapping[str, str]) -> None:
    for name, value in metrics.items():
        print(f"{name}: {value}")
