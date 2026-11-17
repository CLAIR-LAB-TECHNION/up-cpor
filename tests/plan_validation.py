"""Checking a contingent plan in every possible initial world.

A world assigns a value to every hidden fluent so that every ``oneof`` and
``or`` constraint holds. ``possible_worlds`` enumerates them (or samples
``max_worlds`` of them with z3 when there are too many); ``execute_plan``
runs a plan tree in one world with unified-planning's own simulator, built
the way ``SimulatedExecutionEnvironment`` builds it (sensing actions have no
effects), and reports whether every action was applicable and the goal was
reached.
"""
import itertools
import random
from typing import Dict, List, Tuple

from unified_planning.engines.sequential_simulator import UPSequentialSimulator
from unified_planning.model.contingent import SensingAction, SimulatedExecutionEnvironment

ENUMERATION_LIMIT = 20000


def _atom(literal):
    return literal.arg(0) if literal.is_not() else literal


def _literal_value(literal, world):
    value = world.get(_atom(literal))
    if value is None:
        return None
    return (not value) if literal.is_not() else value


def possible_worlds(problem, max_worlds: int = 300, seed: int = 0) -> Tuple[List[Dict], int]:
    """Worlds allowed by the hidden fluents and constraints, and the number of raw combinations."""
    hidden = sorted({_atom(f) for f in problem.hidden_fluents}, key=str)
    oneofs = [list(group) for group in problem.oneof_constraints]
    ors = [list(clause) for clause in problem.or_constraints]
    in_oneof = {_atom(f) for group in oneofs for f in group}
    free = [h for h in hidden if h not in in_oneof]

    combinations = 2 ** len(free)
    for group in oneofs:
        combinations *= len(group)

    worlds = []
    if combinations <= ENUMERATION_LIMIT:
        for choice in itertools.product(*[range(len(g)) for g in oneofs]):
            for free_values in itertools.product((False, True), repeat=len(free)):
                world = {}
                consistent = True
                for group, index in zip(oneofs, choice):
                    for i, literal in enumerate(group):
                        value = (i == index) != literal.is_not()
                        if world.get(_atom(literal), value) != value:
                            consistent = False
                        world[_atom(literal)] = value
                world.update(zip(free, free_values))
                if consistent and all(any(_literal_value(l, world) for l in clause) for clause in ors):
                    worlds.append(world)
        if len(worlds) > max_worlds:
            worlds = random.Random(seed).sample(worlds, max_worlds)
        return worlds, combinations

    import z3
    variables = {h: z3.Bool(f"h{i}") for i, h in enumerate(hidden)}

    def z3_literal(literal):
        v = variables[_atom(literal)]
        return z3.Not(v) if literal.is_not() else v

    solver = z3.Solver()
    solver.set("random_seed", seed)
    for group in oneofs:
        literals = [z3_literal(l) for l in group]
        solver.add(z3.Or(literals))
        solver.add(z3.AtMost(*literals, 1))
    for clause in ors:
        solver.add(z3.Or([z3_literal(l) for l in clause]))
    while len(worlds) < max_worlds and solver.check() == z3.sat:
        model = solver.model()
        world = {h: z3.is_true(model.eval(v, model_completion=True)) for h, v in variables.items()}
        worlds.append(world)
        solver.add(z3.Or([v != model.eval(v, model_completion=True) for v in variables.values()]))
    return worlds, combinations


def execute_plan(problem, world: Dict, root_node, max_steps: int = 10000) -> str:
    """Run the plan in `world`: "ok", or a description of what went wrong."""
    environment = SimulatedExecutionEnvironment.__new__(SimulatedExecutionEnvironment)
    deterministic = environment._get_stateless_deterministic_problem_clone(problem)
    for fluent, value in world.items():
        deterministic.set_initial_value(fluent, value)
    simulator = UPSequentialSimulator(deterministic, False)
    state = simulator.get_initial_state()

    node = root_node
    for _ in range(max_steps):
        if node is None:
            break
        instance = node.action_instance
        next_state = simulator.apply(state, deterministic.action(instance.action.name), instance.actual_parameters)
        if next_state is None:
            return f"inapplicable: {instance}"
        state = next_state
        if not node.children:
            break
        if isinstance(instance.action, SensingAction):
            substitution = dict(zip(instance.action.parameters, instance.actual_parameters))
            observation = {o.substitute(substitution): state.get_value(o.substitute(substitution))
                           for o in instance.action.observed_fluents}
            key = sorted((str(k), str(v)) for k, v in observation.items())
            matching = [child for obs, child in node.children if sorted((str(k), str(v)) for k, v in obs.items()) == key]
            if not matching:
                break  # a branch without a node: the goal already holds there
            node = matching[0]
        else:
            node = node.children[0][1]
    else:
        return "too many steps"
    return "ok" if simulator.is_goal(state) else "goal not reached"
