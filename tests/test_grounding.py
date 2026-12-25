"""Grounding (UpCporConverter): what is sent to the engine for a problem."""
import pytest
import unified_planning.environment as up_environment
from unified_planning.io import PDDLReader

from domains import domain_files
from up_cpor.problem_grounder import UpCporConverter


def _ground(domain: str) -> UpCporConverter:
    problem = PDDLReader(up_environment.get_environment()).parse_problem(*domain_files(domain))
    converter = UpCporConverter()
    converter.generate_native_problem(problem)
    return converter


def test_static_fluents_get_no_id():
    converter = _ground("unix1")
    assert not any(name.startswith("sub-dir") for name in converter.fluent_to_id)
    assert any(name.startswith("file-in-dir") for name in converter.fluent_to_id)


def test_oneof_constraints_are_sent():
    converter = _ground("unix1")
    oneofs = converter.grounded_data['oneofs']
    assert oneofs and all(len(group) >= 2 for group in oneofs)


def test_or_constraints_are_sent():
    converter = _ground("wumpus05")
    clauses = converter.grounded_data['or_clauses']
    assert clauses
    assert all(isinstance(fact_id, int) and isinstance(value, bool) for clause in clauses for fact_id, value in clause)


def test_sensing_actions_observe_one_fact_and_have_no_effects():
    converter = _ground("scan")
    sensing = [a for a in converter.grounded_data['actions'] if a['observe_id'] != -1]
    assert sensing
    assert all(not a['eff_facts'] and not a['conditional_effects'] for a in sensing)


def test_forall_effects_are_expanded():
    converter = _ground("medpks6")
    stain = [a for a in converter.grounded_data['actions']
             if converter.action_id_to_up_action[a['id']].action.name == "stain"]
    assert len(stain) == 1 and len(stain[0]['conditional_effects']) == 6


def test_conditional_effects_make_the_problem_not_simple():
    assert _ground("unix1").grounded_data['is_simple']
    assert not _ground("localize5").grounded_data['is_simple']


def test_action_ids_map_back_to_up_actions():
    converter = _ground("unix1")
    assert sorted(converter.action_id_to_up_action) == list(range(len(converter.grounded_data['actions'])))


def test_sensing_action_observing_two_facts_is_rejected(tmp_path):
    (tmp_path / "d.pddl").write_text("""
(define (domain two-obs)
  (:requirements :strips :contingent)
  (:predicates (p) (q) (done))
  (:action look :parameters () :observe (and (p) (q)))
  (:action finish :parameters () :precondition (and (p) (q)) :effect (done)))
""")
    (tmp_path / "p.pddl").write_text("""
(define (problem two-obs-1) (:domain two-obs)
  (:init (unknown (p)) (unknown (q)))
  (:goal (done)))
""")
    problem = PDDLReader(up_environment.get_environment()).parse_problem(str(tmp_path / "d.pddl"), str(tmp_path / "p.pddl"))
    with pytest.raises(ValueError, match="observes 2 fluents"):
        UpCporConverter().generate_native_problem(problem)
