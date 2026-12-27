# SPDX-License-Identifier: GPL-3.0-or-later
"""The meta-engines: that they plan with the engine they are given, and how parameters are shared out."""

import io
import json

import pytest
from unified_planning.engines import Engine, PlanGenerationResult
from unified_planning.engines import PlanGenerationResultStatus as Status
from unified_planning.engines.mixins import OneshotPlannerMixin
from unified_planning.engines.sequential_simulator import UPSequentialSimulator
from unified_planning.environment import Environment
from unified_planning.exceptions import UPUsageError
from unified_planning.model import Fluent, InstantaneousAction, State
from unified_planning.model.contingent import ContingentProblem, SensingAction
from unified_planning.model.problem_kind import classical_kind
from unified_planning.plans import ActionInstance, SequentialPlan

from up_cpor import CREDITS
from up_cpor.engine import ActionSelectionError, CPORImpl, CPORMetaEngineImpl, SDRImpl, SDRMetaEngineImpl
from up_cpor.simulator import SDRSimulator


class Search(Engine, OneshotPlannerMixin):
    """A breadth-first search that notes how it is used."""

    name = "search"

    def __init__(self, answer=None):
        Engine.__init__(self)
        OneshotPlannerMixin.__init__(self)
        self.answer = answer
        self.problems = []
        self.is_destroyed = False

    @staticmethod
    def supported_kind():
        return classical_kind.clone()

    @staticmethod
    def supports(problem_kind):
        return problem_kind <= classical_kind

    def destroy(self):
        self.is_destroyed = True

    def _solve(self, problem, heuristic=None, timeout=None, output_stream=None):
        self.problems.append(problem)
        if self.answer is not None:
            return PlanGenerationResult(self.answer, None, self.name)
        with UPSequentialSimulator(problem) as simulator:
            paths: list[tuple[State, list[ActionInstance]]] = [(simulator.get_initial_state(), [])]
            for state, path in paths:
                if simulator.is_goal(state):
                    return PlanGenerationResult(Status.SOLVED_SATISFICING, SequentialPlan(path), self.name)
                for action, parameters in simulator.get_applicable_actions(state):
                    paths.append((simulator.apply(state, action, parameters), [*path, ActionInstance(action)]))


@pytest.fixture
def factory():
    environment = Environment()
    environment.credits_stream = None
    environment.factory.add_engine("search", __name__, "Search")
    environment.factory.add_engine("CPORPlanning", "up_cpor.engine", "CPORImpl")
    environment.factory.add_meta_engine("MetaCPORPlanning", "up_cpor.engine", "CPORMetaEngineImpl")
    environment.factory.add_meta_engine("MetaSDRPlanning", "up_cpor.engine", "SDRMetaEngineImpl")
    return environment.factory


def two_doors(environment, hidden=True):
    """One of two doors is open, and going through it reaches the goal. If not `hidden`, the left one is known to be."""
    problem = ContingentProblem("doors", environment)
    left, right, through = (Fluent(name, environment=environment) for name in ("left", "right", "through"))
    for fluent in (left, right, through):
        problem.add_fluent(fluent, default_initial_value=False)
    for door in (left, right):
        go = InstantaneousAction(f"go_{door.name}", _env=environment)
        go.add_precondition(door)
        go.add_effect(through, True)
        problem.add_action(go)
    if hidden:
        look = SensingAction("look", _env=environment)
        look.add_observed_fluent(left())
        problem.add_action(look)
        problem.add_oneof_initial_constraint([left(), right()])
    else:
        problem.set_initial_value(left, True)
    problem.add_goal(through)
    return problem


def test_offline_with_the_wrapped_engine(factory):
    problem = two_doors(factory.environment)
    with factory.OneshotPlanner(name="MetaCPORPlanning[search]", params={"random_seed": 1}) as planner:
        result = planner.solve(problem)
        planner.solve(two_doors(other := Environment(), hidden=False))
    root = result.plan.root_node
    assert (result.status, result.engine_name) == (Status.SOLVED_SATISFICING, "MetaCPORPlanning[search]")
    assert root.action_instance.action is problem.action("look")
    assert {child.action_instance.action.name for _, child in root.children} == {"go_left", "go_right"}
    assert int(result.metrics["classical_planner_calls"]) == 2
    environments = [classical.environment for classical in planner.engine.problems]
    assert environments == [factory.environment, factory.environment, other]
    assert planner.engine.is_destroyed


@pytest.mark.parametrize("seed", range(4))
def test_online_with_the_wrapped_engine(factory, seed):
    problem = two_doors(factory.environment)
    environment = SDRSimulator(problem, seed)
    with factory.ActionSelector(name="MetaSDRPlanning[search]", problem=problem) as planner:
        while (action := planner.get_action()) is not None:
            planner.update(environment.apply(action))
        assert planner.name == "MetaSDRPlanning[search]"
    assert environment.is_goal_reached()
    assert {classical.environment for classical in planner.engine.problems} == {factory.environment}
    assert planner.engine.is_destroyed


@pytest.mark.filterwarnings("ignore:This process .* is multi-threaded")
def test_a_solve_in_parallel_processes(factory):
    problem = two_doors(factory.environment)
    parameters = [{"random_seed": 1}, {"answer": Status.UNSOLVABLE_INCOMPLETELY}]
    with factory.OneshotPlanner(names=["MetaCPORPlanning[search]"] * 2, params=parameters) as planner:
        result = planner.solve(problem)
    assert result.status == Status.SOLVED_SATISFICING
    assert result.plan.root_node.action_instance.action is problem.action("look")


def test_a_problem_without_uncertainty_takes_one_classical_plan(factory):
    problem = two_doors(factory.environment, hidden=False)
    with factory.OneshotPlanner(name="MetaCPORPlanning[search]") as planner:
        plan = planner.solve(problem).plan
    assert len(planner.engine.problems) == 1
    assert plan.root_node.action_instance.action is problem.action("go_left")
    assert plan.root_node.children == []


@pytest.mark.parametrize("engine", [CPORMetaEngineImpl, SDRMetaEngineImpl])
def test_the_credits(engine):
    assert engine[Search].get_credits() is CREDITS


def test_the_online_engine_closes_its_trace(tmp_path):
    planner = SDRMetaEngineImpl[Search](two_doors(Environment()), trace_path=tmp_path / "trace")
    planner.destroy()
    assert planner._work.reporter._file.closed


def test_parameters_that_are_not_ours_go_to_the_wrapped_engine():
    planner = CPORMetaEngineImpl[Search](sample_size=1, answer=Status.UNSOLVABLE_INCOMPLETELY)
    assert planner._parameters.sample_size == 1
    assert planner.engine.answer == Status.UNSOLVABLE_INCOMPLETELY
    for colour in ("red", None):
        with pytest.raises(TypeError, match="colour"):
            CPORMetaEngineImpl[Search](colour=colour)


def test_the_parameters_mean_the_same_to_all_engines(tmp_path):
    """All of them decide for which worlds the first plan is made."""
    problem = two_doors(Environment())

    def worlds(plan, **parameters):
        plan(verbosity=3, trace_path=tmp_path / "trace", **parameters)
        events = [json.loads(line) for line in (tmp_path / "trace").read_text().splitlines()]
        first_plan = [event["event"] for event in events].index("plan")
        return [event for event in events[:first_plan] if event["event"] == "world"]

    engines = [
        lambda **parameters: CPORImpl(**parameters).solve(problem),
        lambda **parameters: CPORMetaEngineImpl[Search](**parameters).solve(problem),
        lambda **parameters: SDRImpl(problem, **parameters).get_action(),
        lambda **parameters: SDRMetaEngineImpl[Search](problem, **parameters).get_action(),
    ]
    given = {"random_seed": 1, "sample_size": 3, "sampler": "diverse"}
    expected = worlds(engines[0], **given)
    assert all(worlds(plan, **given) == expected for plan in engines)
    for name in given:
        assert worlds(engines[0], **{other: value for other, value in given.items() if other != name}) != expected


def test_reuse_time_limits_and_the_output_stream_work_as_in_the_other_engines():
    problem = two_doors(Environment())
    for reuse in (False, True):
        result = CPORMetaEngineImpl[Search](reuse=reuse).solve(problem)
        assert ("reuse_test_calls" in result.metrics) == reuse
    stream = io.StringIO()
    result = CPORMetaEngineImpl[Search]().solve(problem, timeout=0, output_stream=stream)
    assert result.status == Status.TIMEOUT
    assert stream.getvalue().startswith("TIMEOUT: grounding ended")
    with pytest.raises(ActionSelectionError) as error:
        SDRMetaEngineImpl[Search](problem, timeout=0)
    assert error.value.status == Status.TIMEOUT


def test_a_failure_of_the_wrapped_engine_is_reported(factory):
    problem = two_doors(factory.environment)
    result = CPORMetaEngineImpl[Search](answer=Status.INTERNAL_ERROR).solve(problem)
    assert result.status == Status.INTERNAL_ERROR
    assert "search" in result.log_messages[0].message
    with pytest.raises(ActionSelectionError, match="search") as error:
        SDRMetaEngineImpl[Search](problem, answer=Status.UNSOLVABLE_INCOMPLETELY).get_action()
    assert error.value.status == Status.UNSOLVABLE_INCOMPLETELY


@pytest.fixture
def destroyed(monkeypatch):
    """The wrapped engines, every time that one is destroyed."""
    engines = []
    monkeypatch.setattr(Search, "destroy", lambda self: engines.append(self))
    return engines


@pytest.mark.filterwarnings("ignore:We cannot establish")
def test_a_problem_that_is_not_supported(destroyed):
    """It is a failure like others. Online, the wrapped engine is destroyed, because nobody else can do it."""
    problem = two_doors(environment := Environment())
    problem.add_fluent("level", environment.type_manager.IntType(), default_initial_value=0)
    assert CPORMetaEngineImpl[Search]().solve(problem).status == Status.UNSUPPORTED_PROBLEM
    assert destroyed == []
    with pytest.raises(ActionSelectionError) as error:
        SDRMetaEngineImpl[Search](problem)
    assert error.value.status == Status.UNSUPPORTED_PROBLEM
    assert len(destroyed) == 1
    with pytest.raises(UPUsageError):
        SDRMetaEngineImpl[Search](problem, error_on_failed_checks=True)
    assert len(destroyed) == 2


def raising(error):
    def fail(*_):
        raise error

    return fail


@pytest.mark.parametrize("part", ["_Work", "ground", "WrappedPlanner"])
def test_ctrl_c_while_an_online_engine_is_made_destroys_the_wrapped_engine(monkeypatch, destroyed, part):
    monkeypatch.setattr(f"up_cpor.engine.{part}", raising(KeyboardInterrupt()))
    with pytest.raises(KeyboardInterrupt):
        SDRMetaEngineImpl[Search](two_doors(Environment()))
    assert len(destroyed) == 1


@pytest.mark.parametrize(
    "make",
    [
        lambda wrapped: CPORMetaEngineImpl[wrapped](),
        lambda wrapped: SDRMetaEngineImpl[wrapped](two_doors(Environment())),
    ],
    ids=["CPOR", "SDR"],
)
def test_a_wrapped_engine_that_refuses_a_setting_is_destroyed(destroyed, make):
    class Stubborn(Search):
        error_on_failed_checks = property(lambda self: True, raising(AttributeError()))

    with pytest.raises(AttributeError):
        make(Stubborn)
    assert len(destroyed) == 1


def test_a_failure_to_connect_the_wrapped_engine_has_a_status(monkeypatch, destroyed):
    """Offline, the wrapped engine can be used for another solve."""
    problem = two_doors(Environment())
    monkeypatch.setattr("up_cpor.engine.WrappedPlanner", raising(MemoryError()))
    result = CPORMetaEngineImpl[Search]().solve(problem)
    assert (result.status, result.plan, result.metrics["stage"]) == (Status.MEMOUT, None, "planning")
    assert destroyed == []
    with pytest.raises(ActionSelectionError) as error:
        SDRMetaEngineImpl[Search](problem)
    assert (error.value.status, error.value.stage) == (Status.MEMOUT, "planning")
    assert len(destroyed) == 1


def test_the_problems_that_are_supported_do_not_depend_on_the_wrapped_engine():
    for meta_engine in (CPORMetaEngineImpl, SDRMetaEngineImpl):
        assert meta_engine[Search].supported_kind() == CPORImpl.supported_kind()
        assert meta_engine[Search].supports(two_doors(Environment()).kind)


def test_engines_of_this_package_are_not_wrapped(factory):
    names = [name for name in factory.engines if name.startswith("Meta")]
    assert "MetaSDRPlanning[search]" in names
    assert not [name for name in names if "CPORPlanning" in name.removeprefix("MetaCPORPlanning")]
