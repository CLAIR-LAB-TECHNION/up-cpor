// The Z3 history encoding (Z3BMCManager) and the history-based queries of
// BeliefState, on the same three-room toy as test_regression.cpp.
#include "../BeliefState.hpp"
#include "../Z3BMCManager.hpp"
#include "test_helpers.hpp"

using namespace CPOR;

namespace {
constexpr int OK = 0, AT1 = 1, AT2 = 2, AT3 = 3, FREE_A = 4, FREE_B = 5;

void load_toy() {
    ProblemDef& problem = fresh_problem(6);
    problem.oneofs.push_back({AT1, AT2, AT3});

    GroundedAction checking;
    checking.id = 0;
    checking.guaranteed_effects.push_back({OK, true});
    checking.conditional_effects.push_back({{OK, OP_NOT, AT1, OP_AND}, {{FREE_A, true}, {FREE_B, false}}, {}});
    checking.conditional_effects.push_back({{OK, OP_NOT, AT2, OP_AND}, {{FREE_A, true}, {FREE_B, false}}, {}});
    checking.conditional_effects.push_back({{OK, OP_NOT, AT3, OP_AND}, {{FREE_A, false}, {FREE_B, true}}, {}});

    GroundedAction sense;
    sense.id = 1;
    sense.observe_predicate_id = FREE_A;

    GroundedAction wait;  // no effects
    wait.id = 2;

    problem.actions = {checking, sense, wait};
}
} // namespace

int main() {
    load_toy();
    const ProblemDef& problem = get_global_problem();
    const GroundedAction& checking = problem.actions[0];
    const GroundedAction& sense = problem.actions[1];
    const GroundedAction& wait = problem.actions[2];

    PartiallySpecifiedState s0(6);
    s0.set_known_value(OK, false);
    PartiallySpecifiedState s1 = s0;
    ActionApplier::apply_action(checking, s1);
    PartiallySpecifiedState s2 = s1;   // observed free-a = true
    s2.set_known_value(FREE_A, true);
    PartiallySpecifiedState s2b = s1;  // observed free-a = false
    s2b.set_known_value(FREE_A, false);

    // A tree: 0 -> 1 (checking) -> 2 (free-a true) and 3 (free-a false).
    Z3BMCManager bmc(6);
    bmc.build_root(0, s0, problem);
    bmc.build_child(1, 0, checking, s1, problem);
    bmc.build_child(2, 1, sense, s2, problem);
    bmc.build_child(3, 1, sense, s2b, problem);

    bmc.enter_node(2, 1);
    check(bmc.is_impossible(2, AT3, true), "node 2: room 3 is impossible after observing free-a = true");
    check(!bmc.is_impossible(2, AT1, true) && !bmc.is_impossible(2, AT1, false), "node 2: room 1 stays open");
    check(bmc.is_impossible(2, FREE_A, false), "node 2: the observed value is known");

    auto impossible = bmc.extend_and_sample(2, wait, world_with({OK, FREE_A, AT3}), problem);
    check(!impossible.has_value(), "extend_and_sample: a world in room 3 is impossible");
    PartiallySpecifiedState in_room1 = s2;
    in_room1.set_known_value(AT1, true);
    auto possible = bmc.extend_and_sample(2, wait, in_room1, problem);
    check(possible.has_value() && possible->is_true(AT1) && possible->is_false(AT3) && possible->is_true(FREE_A),
          "extend_and_sample: a world in room 1 is returned, consistent with the history");
    bmc.exit_node();

    bmc.enter_node(1, 0);
    check(!bmc.is_impossible(1, AT3, true), "node 1 (before the observation) does not know it");
    bmc.exit_node();

    bmc.enter_node(3, 1);
    check(bmc.is_impossible(3, AT1, true) && bmc.is_impossible(3, AT2, true) && !bmc.is_impossible(3, AT3, true),
          "node 3 (the other observation) proves room 3, independently of node 2");
    bmc.exit_node();

    // The same questions through BeliefState (a linear history, throwaway solvers).
    BeliefState belief(s0);
    belief.apply_forward_action(0, s1);
    belief.apply_forward_action(1, s2);
    check(belief.is_entailed_by_history({AT3, OP_NOT}, problem), "is_entailed_by_history: not in room 3");
    check(!belief.is_entailed_by_history({AT1}, problem), "is_entailed_by_history: not known to be in room 1");
    auto worlds = belief.sample_current_worlds(problem, 5);
    bool all_consistent = !worlds.empty() && worlds.size() <= 2;
    for (const auto& w : worlds) all_consistent = all_consistent && w.is_true(FREE_A) && w.is_false(AT3);
    check(all_consistent, "sample_current_worlds: only worlds consistent with the history (rooms 1 and 2)");

    // An unconditional write overridden by a conditional effect: the encoding
    // must follow ActionApplier (the conditional effect wins), not contradict it.
    ProblemDef& p2 = fresh_problem(2);  // 0 x, 1 c
    GroundedAction set_x;
    set_x.id = 0;
    set_x.guaranteed_effects = {{0, false}};
    set_x.conditional_effects.push_back({{1}, {{0, true}}, {}});
    p2.actions = {set_x};
    PartiallySpecifiedState r0(2);
    r0.set_known_value(1, true);
    PartiallySpecifiedState r1 = r0;
    ActionApplier::apply_action(set_x, r1);
    check(r1.is_true(0), "ActionApplier: the conditional effect overrides the unconditional one");
    BeliefState overwrite(r0);
    overwrite.apply_forward_action(0, r1);
    check(!overwrite.sample_current_worlds(p2, 1).empty(), "the encoding of that history is consistent");
    check(!overwrite.is_entailed_by_history({OP_FALSE}, p2), "and does not prove FALSE");

    std::cout << "All history encoding tests passed." << std::endl;
    return 0;
}
