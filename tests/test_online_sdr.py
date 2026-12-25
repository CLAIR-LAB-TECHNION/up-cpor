"""Online SDR (SDRPlanning) reaches the goal against unified-planning's
simulated environment, and against the native SDRSimulator."""
import pytest
import unified_planning.environment as up_environment
from unified_planning.io import PDDLReader
from unified_planning.model.contingent import SimulatedExecutionEnvironment

from domains import domain_files
from up_cpor.simulator import SDRSimulator

ONLINE_DOMAINS = ("unix1", "blocks2", "doors5", "colorballs2-2", "localize5", "wumpus05",
                  "scan", "medpks", "medpks6", "elog", "keys", "rocks")
EPISODES = 3
MAX_STEPS = 300


def _environment():
    env = up_environment.get_environment()
    env.credits_stream = None
    if "SDRPlanning" not in env.factory.engines:
        env.factory.add_engine("SDRPlanning", "up_cpor.engine", "SDRImpl")
    return env


def _run_episode(env, problem, make_simulator) -> bool:
    with env.factory.ActionSelector(name="SDRPlanning", problem=problem) as solver:
        simulator = make_simulator(problem)
        for _ in range(MAX_STEPS):
            if simulator.is_goal_reached():
                return True
            action = solver.get_action()
            if action is None:
                return simulator.is_goal_reached()
            solver.update(simulator.apply(action))
        return simulator.is_goal_reached()


@pytest.mark.parametrize("domain", ONLINE_DOMAINS)
def test_sdr_reaches_goal_in_simulated_environment(domain: str):
    env = _environment()
    problem = PDDLReader(env).parse_problem(*domain_files(domain))
    reached = sum(_run_episode(env, problem, SimulatedExecutionEnvironment) for _ in range(EPISODES))
    assert reached == EPISODES, f"{domain}: {reached}/{EPISODES} episodes reached the goal"


@pytest.mark.parametrize("domain", ("unix1", "doors5", "wumpus05", "medpks"))
def test_sdr_reaches_goal_in_native_simulator(domain: str):
    env = _environment()
    problem = PDDLReader(env).parse_problem(*domain_files(domain))
    assert _run_episode(env, problem, SDRSimulator), f"{domain}: the episode did not reach the goal"
