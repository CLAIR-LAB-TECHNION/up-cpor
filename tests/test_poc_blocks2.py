"""Example script: solve blocks2 with CPORPlanning and print the plan.

Run directly with ``python tests/test_poc_blocks2.py`` (it defines no pytest test).
"""
import os

import unified_planning.environment as environment
from unified_planning.engines.results import PlanGenerationResultStatus
from unified_planning.io import PDDLReader
from unified_planning.shortcuts import OneshotPlanner


def run_poc():
    print("Starting POC pipeline for blocks2...")
    base_dir = os.path.dirname(os.path.abspath(__file__))
    domain_path = os.path.join(base_dir, "blocks2", "d.pddl")
    problem_path = os.path.join(base_dir, "blocks2", "p.pddl")
    if not os.path.exists(domain_path) or not os.path.exists(problem_path):
        print(f"Error: could not find {domain_path} or {problem_path}")
        return

    problem = PDDLReader().parse_problem(domain_path, problem_path)
    print(f"Parsed problem: {problem.name}")

    env = environment.get_environment()
    env.factory.add_engine('CPORPlanning', 'up_cpor.engine', 'CPORImpl')

    with OneshotPlanner(name='CPORPlanning') as planner:
        result = planner.solve(problem)
    if result.status == PlanGenerationResultStatus.SOLVED_SATISFICING:
        print("\nPOC Success! Plan found:")
        print(result.plan)
    else:
        print(f"\nPOC Failed to find a solution ({result.status}).")


if __name__ == '__main__':
    run_poc()
