"""ctypes bindings to the native engine (``libcpor_core.so``).

Every C function the Python side calls is declared here with its exact
argument and return types; ctypes would otherwise guess ``int`` and could
corrupt memory. Boolean arrays are passed as ``uint8`` (one byte per value)
so their layout never depends on how the compiler represents ``bool``.

The problem is loaded once with :func:`load_problem_to_cpp`, then solved
offline (:func:`solve_native_cpor_loop` / :func:`solve_native`), run online
(``sdr_*``), or simulated (``sim_*``).
"""
import ctypes
import os
from typing import Any, Dict


def get_lib_path() -> str:
    """Return the path of ``libcpor_core.so`` (repository root or a build folder)."""
    base_dir = os.path.dirname(os.path.abspath(__file__))
    possible_paths = [
        os.path.join(base_dir, "..", "libcpor_core.so"),
        os.path.join(base_dir, "..", "build", "libcpor_core.so"),
        os.path.join(base_dir, "cpp", "build", "libcpor_core.so"),
    ]

    for path in possible_paths:
        normalized = os.path.abspath(path)
        if os.path.exists(normalized):
            return normalized

    searched = ", ".join(os.path.abspath(path) for path in possible_paths)
    raise FileNotFoundError(f"Could not find libcpor_core.so. Looked in: {searched}")


_LIB_PATH = get_lib_path()
cpor_lib = ctypes.CDLL(_LIB_PATH)

_INT_ARRAY = ctypes.POINTER(ctypes.c_int)
_BYTE_ARRAY = ctypes.POINTER(ctypes.c_uint8)

# --- Problem loading ---------------------------------------------------------
cpor_lib.init_problem.argtypes = [ctypes.c_int, ctypes.c_int]
cpor_lib.set_problem_is_simple.argtypes = [ctypes.c_bool]
cpor_lib.set_problem_is_simple.restype = None
cpor_lib.add_initial_fact.argtypes = [ctypes.c_int]
cpor_lib.add_initial_false_fact.argtypes = [ctypes.c_int]
cpor_lib.add_initial_function_value.argtypes = [ctypes.c_int, ctypes.c_double]
cpor_lib.set_goal_rpn.argtypes = [_INT_ARRAY, ctypes.c_int]
cpor_lib.add_oneof_group.argtypes = [_INT_ARRAY, ctypes.c_int]
cpor_lib.add_or_clause.argtypes = [_INT_ARRAY, _BYTE_ARRAY, ctypes.c_int]
cpor_lib.add_or_clause.restype = None
cpor_lib.add_deadend_rpn.argtypes = [_INT_ARRAY, ctypes.c_int]
cpor_lib.add_grounded_action_to_cpp.argtypes = [
    ctypes.c_int,
    _INT_ARRAY, ctypes.c_int,
    _INT_ARRAY, _BYTE_ARRAY, ctypes.c_int,
    ctypes.c_int,
]
cpor_lib.add_conditional_effect_to_action.argtypes = [
    ctypes.c_int,
    _INT_ARRAY, ctypes.c_int,
    _INT_ARRAY, _BYTE_ARRAY, ctypes.c_int,
]
cpor_lib.add_nondeterministic_effect.argtypes = [ctypes.c_int, ctypes.c_int]
cpor_lib.print_problem_stats.argtypes = []
cpor_lib.print_problem_stats.restype = None

# --- Offline solving and plan-tree extraction ----------------------------------
cpor_lib.solve_native.argtypes = []
cpor_lib.solve_native.restype = ctypes.c_bool
cpor_lib.solve_native_cpor_loop.argtypes = []
cpor_lib.solve_native_cpor_loop.restype = ctypes.c_bool
cpor_lib.get_cpor_loop_fallback_count.argtypes = []
cpor_lib.get_cpor_loop_fallback_count.restype = ctypes.c_int
cpor_lib.get_root_node_index.argtypes = []
cpor_lib.get_root_node_index.restype = ctypes.c_int
cpor_lib.get_chosen_action.argtypes = [ctypes.c_int]
cpor_lib.get_chosen_action.restype = ctypes.c_int
cpor_lib.get_node_is_solved.argtypes = [ctypes.c_int]
cpor_lib.get_node_is_solved.restype = ctypes.c_int
cpor_lib.get_single_child.argtypes = [ctypes.c_int]
cpor_lib.get_single_child.restype = ctypes.c_int
cpor_lib.get_true_child.argtypes = [ctypes.c_int]
cpor_lib.get_true_child.restype = ctypes.c_int
cpor_lib.get_false_child.argtypes = [ctypes.c_int]
cpor_lib.get_false_child.restype = ctypes.c_int

# --- Online SDR session --------------------------------------------------------
cpor_lib.sdr_session_init.argtypes = []
cpor_lib.sdr_session_init.restype = None
cpor_lib.sdr_get_next_action.argtypes = []
cpor_lib.sdr_get_next_action.restype = ctypes.c_int
cpor_lib.sdr_apply_observation.argtypes = [ctypes.c_bool]
cpor_lib.sdr_apply_observation.restype = ctypes.c_bool
cpor_lib.sdr_session_destroy.argtypes = []
cpor_lib.sdr_session_destroy.restype = None

# --- Native execution environment (simulator) ----------------------------------
cpor_lib.sim_session_init.argtypes = []
cpor_lib.sim_session_init.restype = ctypes.c_bool
cpor_lib.sim_apply_action.argtypes = [ctypes.c_int]
cpor_lib.sim_apply_action.restype = ctypes.c_bool
cpor_lib.sim_get_fact_value.argtypes = [ctypes.c_int]
cpor_lib.sim_get_fact_value.restype = ctypes.c_int
cpor_lib.sim_is_goal_reached.argtypes = []
cpor_lib.sim_is_goal_reached.restype = ctypes.c_bool
cpor_lib.sim_session_destroy.argtypes = []
cpor_lib.sim_session_destroy.restype = None


def _int_array(values):
    return (ctypes.c_int * len(values))(*values)


def _byte_array(values):
    return (ctypes.c_uint8 * len(values))(*[1 if v else 0 for v in values])


def load_problem_to_cpp(grounded_data: Dict[str, Any]) -> None:
    """Load a grounded problem (the dict built by ``UpCporConverter``) into the engine.

    ``init_problem`` must come first: it clears the previously loaded problem.
    """
    print("[NativeAPI] Initializing C++ Environment...")
    cpor_lib.init_problem(grounded_data['total_predicates'], grounded_data.get('total_functions', 0))
    # Plan Graph Compaction is only enabled for problems without conditional effects.
    cpor_lib.set_problem_is_simple(bool(grounded_data.get('is_simple', False)))

    for fact in grounded_data['initial_true']:
        cpor_lib.add_initial_fact(fact)
    for fact in grounded_data['initial_false']:
        cpor_lib.add_initial_false_fact(fact)
    for func in grounded_data.get('initial_functions', []):
        cpor_lib.add_initial_function_value(func['id'], ctypes.c_double(func['val']))

    for group in grounded_data.get('oneofs', []):
        cpor_lib.add_oneof_group(_int_array(group), len(group))
    for clause in grounded_data.get('or_clauses', []):
        cpor_lib.add_or_clause(_int_array([fact_id for fact_id, _ in clause]),
                               _byte_array([value for _, value in clause]), len(clause))
    for rpn in grounded_data.get('deadends', []):
        cpor_lib.add_deadend_rpn(_int_array(rpn), len(rpn))

    print(f"[NativeAPI] Pushing {len(grounded_data['actions'])} actions to C++...")
    for act in grounded_data['actions']:
        pre_rpn, eff_facts, eff_vals = act['pre_rpn'], act['eff_facts'], act['eff_vals']
        cpor_lib.add_grounded_action_to_cpp(
            act['id'],
            _int_array(pre_rpn), len(pre_rpn),
            _int_array(eff_facts), _byte_array(eff_vals), len(eff_facts),
            act['observe_id'],
        )
        for ce in act.get('conditional_effects', []):
            cond_rpn, ce_facts, ce_vals = ce['condition_rpn'], ce['eff_facts'], ce['eff_vals']
            cpor_lib.add_conditional_effect_to_action(
                act['id'],
                _int_array(cond_rpn), len(cond_rpn),
                _int_array(ce_facts), _byte_array(ce_vals), len(ce_facts),
            )
        for nd_fact in act.get('non_deterministic_effects', []):
            cpor_lib.add_nondeterministic_effect(act['id'], nd_fact)

    goal_rpn = grounded_data.get('goal_rpn', [])
    if goal_rpn:
        cpor_lib.set_goal_rpn(_int_array(goal_rpn), len(goal_rpn))

    print("[NativeAPI] Transfer complete.")


def print_problem_stats() -> None:
    """Print the engine's summary of the loaded problem (fact and action counts)."""
    cpor_lib.print_problem_stats()


# --- Offline solving -------------------------------------------------------------

def solve_native() -> bool:
    """Build the plan tree with the exhaustive AND/OR search only."""
    return bool(cpor_lib.solve_native())


def solve_native_cpor_loop() -> bool:
    """Build the plan tree with the CPOR loop (SDR planning, exhaustive search as fallback)."""
    return bool(cpor_lib.solve_native_cpor_loop())


def get_cpor_loop_fallback_count() -> int:
    """How many times the last ``solve_native_cpor_loop`` call used the exhaustive fallback."""
    return cpor_lib.get_cpor_loop_fallback_count()


def get_root_node_index() -> int:
    return cpor_lib.get_root_node_index()


def get_chosen_action(node_idx: int) -> int:
    """Action executed at a node, or -1 for a leaf (goal reached or outcome impossible)."""
    return cpor_lib.get_chosen_action(node_idx)


def get_node_is_solved(node_idx: int) -> bool:
    """Whether a node is solved. A solved leaf also has ``get_chosen_action == -1``."""
    return bool(cpor_lib.get_node_is_solved(node_idx))


def get_single_child(node_idx: int) -> int:
    """Child of a classical-action node, or -1."""
    return cpor_lib.get_single_child(node_idx)


def get_true_child(node_idx: int) -> int:
    """Child of a sensing node for the observation TRUE, or -1."""
    return cpor_lib.get_true_child(node_idx)


def get_false_child(node_idx: int) -> int:
    """Child of a sensing node for the observation FALSE, or -1."""
    return cpor_lib.get_false_child(node_idx)


# --- Online SDR session ------------------------------------------------------------

def sdr_session_init() -> None:
    """Start an online SDR session on the loaded problem."""
    cpor_lib.sdr_session_init()


def sdr_get_next_action() -> int:
    """Next action id to execute; -1 when the goal is reached, -2 on failure."""
    return cpor_lib.sdr_get_next_action()


def sdr_apply_observation(value: bool) -> bool:
    """Report the observed value for the sensing action just returned.

    Returns False if no observation was pending or the value contradicts the
    problem's constraints.
    """
    return bool(cpor_lib.sdr_apply_observation(value))


def sdr_session_destroy() -> None:
    cpor_lib.sdr_session_destroy()


# --- Native simulator ----------------------------------------------------------------

def sim_session_init() -> bool:
    """Pick one hidden world consistent with the initial constraints as ground truth.

    Returns False if no such world exists.
    """
    return bool(cpor_lib.sim_session_init())


def sim_apply_action(action_id: int) -> bool:
    """Apply an action to the ground truth; False (state unchanged) if it isn't applicable."""
    return bool(cpor_lib.sim_apply_action(action_id))


def sim_get_fact_value(fact_id: int) -> int:
    """Value of a fact in the ground truth: 1, 0, or -1 (no session / invalid id)."""
    return cpor_lib.sim_get_fact_value(fact_id)


def sim_is_goal_reached() -> bool:
    return bool(cpor_lib.sim_is_goal_reached())


def sim_session_destroy() -> None:
    cpor_lib.sim_session_destroy()
