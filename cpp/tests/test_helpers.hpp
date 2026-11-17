#pragma once
#include <cstdlib>
#include <functional>
#include <iostream>
#include <vector>
#include "../ActionApplier.hpp"
#include "../Evaluator.hpp"
#include "../ProblemData.hpp"
#include "../State.hpp"
#include "../native_bridge.h"

/**
 * Shared helpers for the C++ test programs. Each program is a main() that
 * calls check() for every expectation and exits with status 1 on the first
 * failure (independent of NDEBUG, unlike assert).
 */

inline void check(bool condition, const char* description) {
    if (!condition) {
        std::cerr << "[FAILED] " << description << std::endl;
        std::exit(1);
    }
    std::cout << "[PASSED] " << description << std::endl;
}

/** Replaces the loaded problem with an empty one with `total_predicates` facts. */
inline ProblemDef& fresh_problem(int total_predicates) {
    reset_global_problem();
    ProblemDef& problem = get_global_problem();
    problem.total_predicates = total_predicates;
    problem.comparable_mask.assign((total_predicates / 64) + 1, ~0ULL);
    return problem;
}

/** A belief over the loaded problem where every fact is known false except `true_facts`. */
inline PartiallySpecifiedState world_with(const std::vector<int>& true_facts) {
    PartiallySpecifiedState world(get_global_problem().total_predicates);
    for (int f = 0; f < get_global_problem().total_predicates; ++f) world.set_known_value(f, false);
    for (int f : true_facts) world.set_known_value(f, true);
    return world;
}

/** Adds an action through the C interface (as Python does). */
inline void bridge_add_action(int id, std::vector<int> pre, std::vector<std::pair<int, bool>> effects, int observe_id) {
    std::vector<int> facts;
    std::vector<uint8_t> values;
    for (const auto& e : effects) { facts.push_back(e.first); values.push_back(e.second ? 1 : 0); }
    add_grounded_action_to_cpp(id, pre.data(), static_cast<int>(pre.size()),
                               facts.data(), values.data(), static_cast<int>(facts.size()), observe_id);
}

/**
 * "mini-unix" (study_notes/00) through the C interface: a file is in
 * directory a or in b (oneof), the agent is in root, and the goal is the file
 * in root. Only `ls` inside a directory tells where the file is.
 *
 * Facts: 0 in-root, 1 in-a, 2 in-b, 3 cur-root, 4 cur-a, 5 cur-b.
 * Actions: 0/1 cd-down to a/b, 2/3 cd-up from a/b, 4/5 ls in a/b,
 * 6/7 mv from a/b to root.
 */
namespace mini_unix {
constexpr int IN_ROOT = 0, IN_A = 1, IN_B = 2, CUR_ROOT = 3, CUR_A = 4, CUR_B = 5;
constexpr int CD_DOWN_A = 0, CD_DOWN_B = 1, CD_UP_A = 2, CD_UP_B = 3, LS_A = 4, LS_B = 5, MV_A = 6, MV_B = 7;

inline void load() {
    init_problem(6, 0);
    add_initial_fact(CUR_ROOT);
    add_initial_false_fact(IN_ROOT);
    add_initial_false_fact(CUR_A);
    add_initial_false_fact(CUR_B);
    int goal[] = {IN_ROOT};
    set_goal_rpn(goal, 1);
    int group[] = {IN_A, IN_B};
    add_oneof_group(group, 2);
    set_problem_is_simple(true);

    bridge_add_action(CD_DOWN_A, {CUR_ROOT}, {{CUR_A, true}, {CUR_ROOT, false}}, -1);
    bridge_add_action(CD_DOWN_B, {CUR_ROOT}, {{CUR_B, true}, {CUR_ROOT, false}}, -1);
    bridge_add_action(CD_UP_A, {CUR_A}, {{CUR_ROOT, true}, {CUR_A, false}}, -1);
    bridge_add_action(CD_UP_B, {CUR_B}, {{CUR_ROOT, true}, {CUR_B, false}}, -1);
    bridge_add_action(LS_A, {CUR_A}, {}, IN_A);
    bridge_add_action(LS_B, {CUR_B}, {}, IN_B);
    bridge_add_action(MV_A, {CUR_A, IN_A, OP_AND}, {{IN_A, false}, {IN_ROOT, true}}, -1);
    bridge_add_action(MV_B, {CUR_B, IN_B, OP_AND}, {{IN_B, false}, {IN_ROOT, true}}, -1);
}
} // namespace mini_unix

/**
 * Executes the plan tree built by the last solve in one fully known world.
 * True iff every action is applicable when executed and the goal holds at
 * the leaf. Sensing actions branch on the world's value of the observed fact
 * after the action's own effects.
 */
inline bool execute_plan_in_world(PartiallySpecifiedState world, int max_steps = 200) {
    const ProblemDef& problem = get_global_problem();
    int node = get_root_node_index();
    for (int step = 0; step < max_steps; ++step) {
        int a = get_chosen_action(node);
        if (a == -1) return Evaluator::evaluate(problem.goal_rpn, world, EvalMode::PESSIMISTIC);
        const GroundedAction& action = problem.actions[a];
        if (!Evaluator::evaluate(action.precondition_rpn, world, EvalMode::PESSIMISTIC)) {
            std::cerr << "  action " << a << " is not applicable" << std::endl;
            return false;
        }
        ActionApplier::apply_action(action, world);
        if (get_true_child(node) != -1) {
            node = world.is_true(action.observe_predicate_id) ? get_true_child(node) : get_false_child(node);
        } else {
            node = get_single_child(node);
        }
        if (node == -1) {
            std::cerr << "  the plan ended without a leaf" << std::endl;
            return false;
        }
    }
    std::cerr << "  more than " << max_steps << " steps" << std::endl;
    return false;
}
