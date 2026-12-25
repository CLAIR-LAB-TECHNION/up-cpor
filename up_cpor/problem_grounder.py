"""Grounding: from a unified-planning contingent problem to the engine's integer form.

``UpCporConverter.generate_native_problem`` turns a ``ContingentProblem`` into
plain data -- facts become integer ids, formulas become RPN integer lists --
and loads it into the native engine. ``run_my_grounder_and_solve`` grounds,
solves offline, and converts the engine's plan tree back into a UP
``ContingentPlanNode`` tree.

Only *dynamic* fluents get ids: those an action changes, a sensing action
observes, or the initial belief leaves uncertain. Every other fluent is static
and is replaced by its constant initial value before compiling a formula.
"""
import itertools
from typing import Dict, List, Optional, Set

import unified_planning as up
from unified_planning.model import FNode, OperatorKind, Fluent
from unified_planning.model.walkers import Substituter
from unified_planning.plans import ActionInstance
from unified_planning.plans.contingent_plan import ContingentPlanNode

from up_cpor import native_api

# RPN operator tokens (fact ids are the non-negative tokens). Must match ProblemData.hpp.
OP_AND = -1
OP_OR = -2
OP_NOT = -3
OP_ONEOF = -4
OP_EQUALS = -5
OP_TRUE = -6
OP_FALSE = -7


def _is_sensing(action) -> bool:
    return bool(getattr(action, 'observed_fluents', None))


def _planning_effects(action):
    """The effects the planner models for ``action``.

    unified-planning's ``SimulatedExecutionEnvironment`` replaces every sensing
    action by an effect-free action, so under UP's semantics a sensing action
    changes nothing. Its declared effects are ignored here for the same reason.
    """
    return [] if _is_sensing(action) else action.effects


def _base_fluent_exp(fnode: FNode) -> FNode:
    """The atom of a literal: ``p`` for both ``p`` and ``not p``."""
    return fnode.arg(0) if fnode.is_not() else fnode


class StaticEvaluator(up.model.walkers.dag.DagWalker):
    """Replaces static fluents by their initial value and expands quantifiers.

    ``forall`` / ``exists`` are expanded over the objects of each variable's
    type into ``and`` / ``or``, so every remaining fluent is fully grounded.
    """

    def __init__(self, env, static_fluents: Set[Fluent], initial_values: Dict[FNode, FNode], problem):
        super().__init__()
        self.env = env
        self.static_fluents = static_fluents
        self.initial_values = initial_values
        self.problem = problem
        self.em = env.expression_manager
        self.substituter = Substituter(env)

    def walk_fluent_exp(self, expression: FNode, args: List[FNode], **kwargs) -> FNode:
        if expression.fluent() in self.static_fluents:
            grounded_fluent = self.em.FluentExp(expression.fluent(), args)
            value = self.initial_values.get(grounded_fluent)
            return value if value is not None else self.em.FALSE()
        return self.em.FluentExp(expression.fluent(), args)

    def walk_and(self, expression, args, **kwargs): return self.em.And(args)
    def walk_or(self, expression, args, **kwargs): return self.em.Or(args)
    def walk_not(self, expression, args, **kwargs): return self.em.Not(args[0])
    def walk_implies(self, expression, args, **kwargs): return self.em.Implies(args[0], args[1])
    def walk_iff(self, expression, args, **kwargs): return self.em.Iff(args[0], args[1])
    def walk_equals(self, expression, args, **kwargs): return self.em.Equals(args[0], args[1])
    def walk_int_constant(self, expression, args, **kwargs): return expression
    def walk_real_constant(self, expression, args, **kwargs): return expression
    def walk_bool_constant(self, expression, args, **kwargs): return expression
    def walk_object_exp(self, expression, args, **kwargs): return expression

    # Quantified variables are substituted by walk_forall / walk_exists, which
    # re-walk the body once per object combination.
    def walk_variable_exp(self, expression, args, **kwargs): return expression

    def walk_forall(self, expression: FNode, args: List[FNode], **kwargs) -> FNode:
        return self._expand_quantifier(expression, self.em.And, self.em.TRUE)

    def walk_exists(self, expression: FNode, args: List[FNode], **kwargs) -> FNode:
        return self._expand_quantifier(expression, self.em.Or, self.em.FALSE)

    def _expand_quantifier(self, expression: FNode, combine, vacuous_value) -> FNode:
        body = expression.arg(0)
        variables = list(expression.variables())
        domains = [list(self.problem.objects(var.type)) for var in variables]

        instances = []
        for combo in itertools.product(*domains):
            grounded_body = self.substituter.substitute(body, dict(zip(variables, combo)))
            # A fresh walker: the walker's traversal state can't be reused re-entrantly.
            sub_evaluator = StaticEvaluator(self.env, self.static_fluents, self.initial_values, self.problem)
            instances.append(sub_evaluator.walk(grounded_body))

        return combine(instances) if instances else vacuous_value()


class UpCporConverter:
    """Grounds a UP contingent problem and loads it into the native engine.

    After ``generate_native_problem``:
      * ``fluent_to_id`` / ``id_to_fluent`` map grounded fact strings to ids;
      * ``action_id_to_up_action`` maps engine action ids back to UP action instances;
      * ``grounded_data`` holds the data that was loaded into the engine.
    """

    def __init__(self):
        self.grounded_data: Optional[dict] = None
        self.fluent_to_id: Dict[str, int] = {}
        self.id_to_fluent: Dict[int, str] = {}
        self.action_id_to_up_action: Dict[int, ActionInstance] = {}
        self.next_id = 0

        self.function_to_id: Dict[str, int] = {}
        self.id_to_function: Dict[int, str] = {}
        self.next_func_id = 0

    def generate_native_problem(self, problem: up.model.Problem):
        """Ground ``problem`` and load it into the engine (replacing any loaded problem)."""
        env = problem.environment
        self._em = env.expression_manager
        self._substituter = Substituter(env)
        self._simplifier = env.simplifier

        for action in problem.actions:
            if _is_sensing(action) and len(action.observed_fluents) > 1:
                raise ValueError(
                    f"up_cpor: sensing action '{action.name}' observes "
                    f"{len(action.observed_fluents)} fluents; only one observed fluent "
                    "per sensing action is supported. Split it into one sensing action "
                    "per observed fluent."
                )
            if _is_sensing(action) and action.effects:
                print(f"[Grounder] WARNING: sensing action '{action.name}' declares effects; "
                      "they are ignored, as in unified-planning's execution environment.")

        dynamic_fluents = self._dynamic_fluents(problem)
        self._static_fluents = set(f for f in problem.fluents if f not in dynamic_fluents)
        self._static_evaluator = StaticEvaluator(env, self._static_fluents, problem.initial_values, problem)
        self._build_fluent_dict(problem, dynamic_fluents)

        grounded_data = {
            'total_predicates': len(self.fluent_to_id),
            'total_functions': len(self.function_to_id),
            'initial_true': [],
            'initial_false': [],
            'initial_functions': [],
            'goal_rpn': [],
            'actions': [],
            'oneofs': [],
            'or_clauses': [],
            'deadends': [],
        }

        explicitly_known = self._load_initial_state(problem, grounded_data)
        grounded_data['goal_rpn'] = self._compile_conjunction(problem.goals)
        reachable_actions = self._reachable_actions(problem, explicitly_known)
        grounded_data['actions'] = self._compile_actions(problem, reachable_actions)
        grounded_data['oneofs'] = self._oneof_groups(problem)
        grounded_data['or_clauses'] = self._or_clauses(problem)
        grounded_data['deadends'] = self._dead_ends(problem)
        # Plan Graph Compaction is only sound without conditional effects
        # (Domain.IsSimple in the C# CPOR engine).
        grounded_data['is_simple'] = not any(act['conditional_effects'] for act in grounded_data['actions'])

        self.grounded_data = grounded_data
        native_api.load_problem_to_cpp(grounded_data)
        native_api.print_problem_stats()

    # --- Step 1: which fluents are dynamic --------------------------------------

    @staticmethod
    def _dynamic_fluents(problem) -> Set[Fluent]:
        """Fluents whose value can change or is unknown at run time.

        A fluent that is observed but never changed (e.g. whether a door is
        open) is still dynamic: replacing it by a constant would erase its
        uncertainty.
        """
        dynamic = set()
        for action in problem.actions:
            for eff in _planning_effects(action):
                dynamic.add(eff.fluent.fluent())
            for obs in getattr(action, 'observed_fluents', []):
                dynamic.add(_base_fluent_exp(obs).fluent())
        for group in list(getattr(problem, 'oneof_constraints', [])) + list(getattr(problem, 'or_constraints', [])):
            for f in group:
                dynamic.add(_base_fluent_exp(f).fluent())
        for f in getattr(problem, 'hidden_fluents', ()):
            dynamic.add(_base_fluent_exp(f).fluent())
        return dynamic

    def _build_fluent_dict(self, problem, dynamic_fluents: Set[Fluent]):
        """Give every grounding of every dynamic fluent an id."""
        for fluent in problem.fluents:
            if fluent not in dynamic_fluents:
                continue
            param_lists = [list(problem.objects(p.type)) for p in fluent.signature]
            for combo in itertools.product(*param_lists):
                args = tuple(self._em.ObjectExp(obj) for obj in combo)
                self._register_fluent(fluent, str(self._em.FluentExp(fluent, args)))

    def _register_fluent(self, fluent, fluent_str: str):
        if fluent.type.is_bool_type():
            if fluent_str not in self.fluent_to_id:
                self.fluent_to_id[fluent_str] = self.next_id
                self.id_to_fluent[self.next_id] = fluent_str
                self.next_id += 1
        elif fluent.type.is_int_type() or fluent.type.is_real_type():
            if fluent_str not in self.function_to_id:
                self.function_to_id[fluent_str] = self.next_func_id
                self.id_to_function[self.next_func_id] = fluent_str
                self.next_func_id += 1

    # --- Step 2: initial state -----------------------------------------------------

    def _load_initial_state(self, problem, grounded_data) -> Set[str]:
        """Fill the known initial values; return the strings of the known facts."""
        explicitly_known = set()
        for init_node, value in problem.initial_values.items():
            if init_node.fluent() in self._static_fluents:
                continue
            fluent_str = str(init_node)
            fluent_id = self.fluent_to_id.get(fluent_str)
            if fluent_id is not None:
                if value.is_true():
                    grounded_data['initial_true'].append(fluent_id)
                    explicitly_known.add(fluent_str)
                elif value.is_false():
                    grounded_data['initial_false'].append(fluent_id)
                    explicitly_known.add(fluent_str)
            func_id = self.function_to_id.get(fluent_str)
            if func_id is not None and (value.is_int_constant() or value.is_real_constant()):
                grounded_data['initial_functions'].append({'id': func_id, 'val': float(value.constant_value())})
                explicitly_known.add(fluent_str)
        return explicitly_known

    # --- Step 3: which grounded actions can ever be applicable ---------------------

    def _simplify(self, formula: FNode) -> FNode:
        return self._simplifier.simplify(self._static_evaluator.walk(formula))

    def _reachable_actions(self, problem, explicitly_known: Set[str]):
        """Grounded actions whose preconditions can ever hold.

        A relaxed reachability fixpoint: starting from the known facts plus
        every fact that may initially be true (oneof members, hidden facts),
        an action is kept when every precondition is satisfiable over the
        reachable facts (negations are assumed satisfiable); its positive
        unconditional effects and its observed fact then become reachable.

        Returns a list of ``(action, substitution, simplified preconditions)``.
        """
        reachable_facts = set(explicitly_known)
        for group in getattr(problem, 'oneof_constraints', []):
            for f in group:
                reachable_facts.add(str(f))
        for f in getattr(problem, 'hidden_fluents', ()):
            reachable_facts.add(str(_base_fluent_exp(f)))

        reachable_actions = []
        accepted = set()
        changed = True
        while changed:
            changed = False
            for action in problem.actions:
                param_lists = [list(problem.objects(p.type)) for p in action.parameters]
                for combo in itertools.product(*param_lists):
                    signature = (action.name, combo)
                    if signature in accepted:
                        continue
                    subs = {p: self._em.ObjectExp(obj) for p, obj in zip(action.parameters, combo)}

                    preconditions = []
                    for p in action.preconditions:
                        simplified = self._simplify(self._substituter.substitute(p, subs))
                        if simplified.is_false() or not self._is_satisfiable(simplified, reachable_facts):
                            preconditions = None
                            break
                        preconditions.append(simplified)
                    if preconditions is None:
                        continue

                    reachable_actions.append((action, subs, preconditions))
                    accepted.add(signature)

                    # expand_effect() turns a forall effect into one effect per object.
                    for base_eff in _planning_effects(action):
                        for eff in base_eff.expand_effect(problem):
                            condition = self._simplify(self._substituter.substitute(eff.condition, subs))
                            if eff.value.is_true() and condition.is_true():
                                fluent_str = str(self._substituter.substitute(eff.fluent, subs))
                                if fluent_str not in reachable_facts:
                                    reachable_facts.add(fluent_str)
                                    changed = True
                    if _is_sensing(action):
                        obs_str = str(self._substituter.substitute(action.observed_fluents[0], subs))
                        if obs_str not in reachable_facts:
                            reachable_facts.add(obs_str)
                            changed = True
        return reachable_actions

    def _is_satisfiable(self, node: FNode, reachable_facts: set) -> bool:
        """Relaxed satisfiability: fluents must be reachable, negations always pass."""
        if node.is_true():
            return True
        if node.is_false():
            return False
        if node.is_fluent_exp():
            return str(node) in reachable_facts
        if node.is_and():
            return all(self._is_satisfiable(arg, reachable_facts) for arg in node.args)
        if node.is_or():
            return any(self._is_satisfiable(arg, reachable_facts) for arg in node.args)
        return True

    # --- Step 4: compile the actions -----------------------------------------------

    def _compile_actions(self, problem, reachable_actions) -> List[dict]:
        """One dict per grounded action; its index is the engine's action id."""
        actions = []
        for action_idx, (action, subs, preconditions) in enumerate(reachable_actions):
            self.action_id_to_up_action[action_idx] = ActionInstance(
                action, tuple(subs[p] for p in action.parameters))

            observe_id = -1
            if _is_sensing(action):
                fluent_str = str(self._substituter.substitute(action.observed_fluents[0], subs))
                observe_id = self.fluent_to_id.get(fluent_str, -1)

            act_dict = {
                'id': action_idx,
                'pre_rpn': self._compile_conjunction(preconditions),
                'eff_facts': [],
                'eff_vals': [],
                'conditional_effects': [],
                'non_deterministic_effects': [],
                'observe_id': observe_id,
            }

            # Conditional effects with the same condition are grouped together.
            conditional_map = {}
            for base_eff in _planning_effects(action):
                for eff in base_eff.expand_effect(problem):
                    fluent_str = str(self._substituter.substitute(eff.fluent, subs))
                    if fluent_str not in self.fluent_to_id:
                        continue
                    fluent_id = self.fluent_to_id[fluent_str]
                    value = eff.value.is_true() if eff.value.is_bool_constant() else False
                    condition = self._simplify(self._substituter.substitute(eff.condition, subs))
                    if condition.is_true():
                        act_dict['eff_facts'].append(fluent_id)
                        act_dict['eff_vals'].append(value)
                    elif not condition.is_false():
                        group = conditional_map.setdefault(tuple(self._compile_to_rpn(condition)),
                                                           {'eff_facts': [], 'eff_vals': []})
                        group['eff_facts'].append(fluent_id)
                        group['eff_vals'].append(value)

            for cond_rpn, group in conditional_map.items():
                act_dict['conditional_effects'].append({'condition_rpn': list(cond_rpn), **group})

            for nd_eff in getattr(action, 'non_deterministic_effects', []):
                fluent_str = str(self._substituter.substitute(nd_eff, subs))
                if fluent_str in self.fluent_to_id:
                    act_dict['non_deterministic_effects'].append(self.fluent_to_id[fluent_str])

            actions.append(act_dict)
        return actions

    # --- Step 5: initial-state constraints and dead ends -----------------------------

    def _oneof_groups(self, problem) -> List[List[int]]:
        """``oneof`` constraints as lists of fact ids.

        A group is sent only if every member is a plain dynamic fact: dropping a
        member would change "exactly one of {a, b, c}" into a different
        constraint.
        """
        groups = []
        for oneof_group in getattr(problem, 'oneof_constraints', []):
            members = list(oneof_group)
            if members and all(not f.is_not() and str(f) in self.fluent_to_id for f in members):
                groups.append([self.fluent_to_id[str(f)] for f in members])
            elif members:
                print(f"[Grounder] WARNING: oneof constraint {[str(f) for f in members]} "
                      "has a member that is not a plain dynamic fact; it is not sent to the engine.")
        return groups

    def _or_clauses(self, problem) -> List[List[tuple]]:
        """``or`` constraints as lists of ``(fact_id, value)`` literals.

        Literals over static facts are evaluated now: a true one makes the
        clause trivially satisfied (dropped), a false one is removed from it.
        """
        clauses = []
        for clause in getattr(problem, 'or_constraints', []):
            literals = []
            satisfied = False
            resolvable = True
            for lit in clause:
                positive = not lit.is_not()
                atom = _base_fluent_exp(lit)
                atom_str = str(atom)
                if atom_str in self.fluent_to_id:
                    literals.append((self.fluent_to_id[atom_str], positive))
                elif atom.is_fluent_exp() and atom.fluent() in self._static_fluents:
                    value = problem.initial_values.get(atom)
                    if (value is not None and value.is_true()) == positive:
                        satisfied = True
                        break
                else:
                    resolvable = False
                    break
            if satisfied:
                continue
            if not resolvable:
                print(f"[Grounder] WARNING: or constraint {[str(l) for l in clause]} could not be grounded; it is not sent.")
            elif not literals:
                print(f"[Grounder] WARNING: or constraint {[str(l) for l in clause]} is unsatisfiable.")
            else:
                clauses.append(literals)
        return clauses

    def _dead_ends(self, problem) -> List[List[int]]:
        """Dead-end formulas (states to avoid) as RPN lists."""
        dead_ends = []
        for formula in getattr(problem, 'dead_ends', []):
            simplified = self._simplify(formula)
            if not simplified.is_false():
                rpn = self._compile_to_rpn(simplified)
                if rpn:
                    dead_ends.append(rpn)
        return dead_ends

    # --- Formula compilation ---------------------------------------------------------

    def _compile_conjunction(self, formulas) -> List[int]:
        """RPN of the conjunction of ``formulas`` (each simplified first); [] if none."""
        rpn = []
        for i, formula in enumerate(formulas):
            rpn.extend(self._compile_to_rpn(self._simplify(formula)))
            if i > 0:
                rpn.append(OP_AND)
        return rpn

    def _compile_to_rpn(self, node: FNode) -> List[int]:
        """Compile a grounded formula to RPN.

        n-ary ``and`` / ``or`` / ``=`` are left-folded (``a b OP c OP``), so
        evaluating them needs a constant stack depth however many operands
        there are. ``a -> b`` becomes ``not a or b``; ``a <-> b`` becomes ``a = b``.
        """
        if node.is_true():
            return [OP_TRUE]
        if node.is_false():
            return [OP_FALSE]

        if node.node_type == OperatorKind.FLUENT_EXP:
            fluent_str = str(node)
            if fluent_str not in self.fluent_to_id:
                raise ValueError(f"Fluent '{fluent_str}' has no id: grounding failed.")
            return [self.fluent_to_id[fluent_str]]

        if node.node_type == OperatorKind.IMPLIES:
            if len(node.args) != 2:
                raise ValueError("IMPLIES node does not have exactly 2 arguments.")
            return self._compile_to_rpn(node.args[0]) + [OP_NOT] + self._compile_to_rpn(node.args[1]) + [OP_OR]

        if node.node_type == OperatorKind.IFF:
            if len(node.args) != 2:
                raise ValueError("IFF node does not have exactly 2 arguments.")
            return self._compile_to_rpn(node.args[0]) + self._compile_to_rpn(node.args[1]) + [OP_EQUALS]

        if node.node_type in (OperatorKind.AND, OperatorKind.OR, OperatorKind.EQUALS):
            op_token = {OperatorKind.AND: OP_AND, OperatorKind.OR: OP_OR, OperatorKind.EQUALS: OP_EQUALS}[node.node_type]
            rpn = self._compile_to_rpn(node.args[0])
            for arg in node.args[1:]:
                rpn.extend(self._compile_to_rpn(arg))
                rpn.append(op_token)
            return rpn

        if node.node_type == OperatorKind.NOT:
            if len(node.args) != 1:
                raise ValueError("NOT node does not have exactly 1 argument.")
            return self._compile_to_rpn(node.args[0]) + [OP_NOT]

        raise ValueError(f"Unsupported operator '{node.node_type}'.")


# Returned instead of a root node when the goal holds initially.
EMPTY_PLAN = object()


def run_my_grounder_and_solve(problem, use_cpor_loop: bool = True) -> Optional[ContingentPlanNode]:
    """Ground ``problem``, build its plan tree natively, and return the UP root node.

    ``use_cpor_loop`` selects the algorithm: the CPOR loop (default, with the
    exhaustive search as its fallback) or the exhaustive AND/OR search alone.
    Returns None if no plan was found.
    """
    print(f"[Grounder] Grounding and pushing {problem.name} to C++...")
    converter = UpCporConverter()
    converter.generate_native_problem(problem)

    if use_cpor_loop:
        print("[Native API] Invoking solve_native_cpor_loop()...")
        success = native_api.solve_native_cpor_loop()
        print(f"[Native API] Exhaustive-search fallback invocations: {native_api.get_cpor_loop_fallback_count()}")
    else:
        print("[Native API] Invoking solve_native()...")
        success = native_api.solve_native()

    if not success:
        print("[Native API] No plan found.")
        return None

    print("[Native API] Contingent plan found. Extracting tree...")
    root = _extract_plan(problem, converter)
    return EMPTY_PLAN if root is None else root


def _extract_plan(problem, converter: UpCporConverter) -> Optional[ContingentPlanNode]:
    """Convert the engine's plan tree into UP ``ContingentPlanNode`` objects.

    The engine may share one solved subtree between several parents; the memo
    keeps that sharing (the result is a DAG, not a copied tree). A leaf (goal
    reached, or an observation outcome that can't occur) has no action, so its
    parent simply gets no child for that branch.
    """
    substituter = Substituter(problem.environment)
    em = problem.environment.expression_manager
    node_memo: Dict[int, Optional[ContingentPlanNode]] = {}

    def extract_node(node_idx: int) -> Optional[ContingentPlanNode]:
        if node_idx < 0:
            return None
        if node_idx in node_memo:
            return node_memo[node_idx]

        action_id = native_api.get_chosen_action(node_idx)
        if action_id == -1:
            # Every node reachable from a solved root is solved.
            assert native_api.get_node_is_solved(node_idx), (
                f"extract_node reached an unsolved node (idx={node_idx}) in a solved plan tree")
            node_memo[node_idx] = None
            return None

        action_instance = converter.action_id_to_up_action[action_id]
        node = ContingentPlanNode(action_instance)
        node_memo[node_idx] = node

        true_idx = native_api.get_true_child(node_idx)
        false_idx = native_api.get_false_child(node_idx)
        if true_idx != -1 or false_idx != -1:
            subs = dict(zip(action_instance.action.parameters, action_instance.actual_parameters))
            observed = substituter.substitute(action_instance.action.observed_fluents[0], subs)
            for child_idx, value in ((true_idx, em.TRUE()), (false_idx, em.FALSE())):
                child = extract_node(child_idx)
                if child:
                    node.add_child({observed: value}, child)
        else:
            child = extract_node(native_api.get_single_child(node_idx))
            if child:
                node.add_child({}, child)
        return node

    return extract_node(native_api.get_root_node_index())
