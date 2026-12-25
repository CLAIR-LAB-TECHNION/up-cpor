# SPDX-License-Identifier: GPL-3.0-or-later
"""Contingent problems whose uncertainty is given as a list of possible initial states."""

from collections.abc import Iterable, Mapping

from unified_planning.engines.compilers.utils import get_fresh_name
from unified_planning.exceptions import UPUsageError
from unified_planning.model import Fluent, FNode, Problem
from unified_planning.model.contingent import ContingentProblem
from unified_planning.model.fluent import get_all_fluent_exp


def make_contingent_problem_from_possible_initial_states(
    problem: Problem, states: Iterable[Mapping[FNode, bool]]
) -> ContingentProblem:
    """
    Returns a copy of `problem` that starts in one of `states`. The initial state of `problem` itself is ignored.

    An atom that some states mention and others do not is unknown in the states that omit it. An atom that no state
    mentions has the default value of its fluent.

    :param problem: The problem that provides everything but the initial state.
    :param states: The possible initial states, each a mapping from ground Boolean fluent expressions to values.
    :return: The contingent problem. If the states differ, it has one more fluent per state; exactly one of these
        fluents is true initially, and it implies the values of its state.
    """
    distinct = list({frozenset(state.items()): state for state in states}.values())
    if not distinct:
        raise UPUsageError("At least one possible initial state is required.")
    atoms = list(dict.fromkeys(atom for state in distinct for atom in state))
    boolean_fluents = [fluent for fluent in problem.fluents if fluent.type.is_bool_type()]
    ground_atoms = {atom for fluent in boolean_fluents for atom in get_all_fluent_exp(problem, fluent)}
    for atom in atoms:
        if atom not in ground_atoms:
            raise UPUsageError(f"{atom} is not a ground Boolean fluent of the problem.")
    for value in (value for state in distinct for value in state.values()):
        if not isinstance(value, bool):
            raise UPUsageError(f"The value {value!r} of a possible initial state is not a bool.")

    result = ContingentProblem(problem.name, problem.environment)
    problem._clone_to(result)
    result.explicit_initial_values.clear()

    known = {atom for atom in atoms if len({state.get(atom) for state in distinct}) == 1}
    for atom in atoms:
        if atom in known:
            result.set_initial_value(atom, distinct[0][atom])
        else:
            result.add_unknown_initial_constraint(atom)
    if len(distinct) == 1:
        return result

    em = problem.environment.expression_manager
    selectors = []
    for state in distinct:
        selector = Fluent(get_fresh_name(result, "initial_state"), environment=problem.environment)
        result.add_fluent(selector, default_initial_value=False)
        selectors.append(selector())
        for atom, value in state.items():
            if atom not in known:
                result.add_or_initial_constraint([em.Not(selector), atom if value else em.Not(atom)])
    result.add_oneof_initial_constraint(selectors)
    return result
