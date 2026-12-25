"""The plans CPORPlanning returns are correct: executed in every possible
initial world (or a sample of them for the largest domains), every action is
applicable and the goal is reached."""
import pytest
import unified_planning.environment as up_environment
from unified_planning.engines.results import PlanGenerationResultStatus
from unified_planning.io import PDDLReader

from domains import DOMAINS, EXTRA_DOMAINS, MORE_DOMAINS, domain_files
from plan_validation import execute_plan, possible_worlds

# Fewer sampled worlds where executing the plan in each world is slow.
MAX_WORLDS = {"doors15": 40, "doors7": 100}


def _global_environment():
    # The global environment: unified-planning's PDDL reader cannot parse
    # forall effects into a separately created Environment().
    env = up_environment.get_environment()
    env.credits_stream = None
    if "CPORPlanning" not in env.factory.engines:
        env.factory.add_engine("CPORPlanning", "up_cpor.engine", "CPORImpl")
    return env


@pytest.mark.parametrize("domain", DOMAINS + MORE_DOMAINS + EXTRA_DOMAINS)
def test_plan_reaches_goal_in_every_world(domain: str):
    env = _global_environment()
    problem = PDDLReader(env).parse_problem(*domain_files(domain))
    with env.factory.OneshotPlanner(name="CPORPlanning") as planner:
        result = planner.solve(problem)
    assert result.status == PlanGenerationResultStatus.SOLVED_SATISFICING, f"{domain}: {result.status}"

    worlds, _ = possible_worlds(problem, max_worlds=MAX_WORLDS.get(domain, 300))
    assert worlds, f"{domain}: no possible world"
    failures = []
    for world in worlds:
        outcome = execute_plan(problem, world, result.plan.root_node)
        if outcome != "ok":
            failures.append(outcome)
    assert not failures, f"{domain}: plan fails in {len(failures)}/{len(worlds)} worlds, e.g. {failures[0]}"
