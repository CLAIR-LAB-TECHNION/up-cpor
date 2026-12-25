// Constraints.hpp and ActionApplier: which actions break which initial-state
// constraint, deductions from unbroken constraints only, and knowledge loss.
#include "../Constraints.hpp"
#include "test_helpers.hpp"

using namespace CPOR;

int main() {
    // Facts: 0 at1, 1 at2, 2 at3 (oneof: the robot's position), 3 in-x, 4 in-y,
    // 5 in-elsewhere (oneof {in-x, in-y} only), 6 wall, 7 safe.
    ProblemDef& problem = fresh_problem(8);
    problem.oneofs = {{0, 1, 2}, {3, 4}};
    problem.or_clauses = {{{6, false}, {7, true}}};  // (not wall) or safe

    // 0: move right -- (when at1 (not at1, at2)) (when at2 (not at2, at3)): a "move" keeps the oneof.
    GroundedAction move;
    move.id = 0;
    move.conditional_effects.push_back({{0}, {{0, false}, {1, true}}, {}});
    move.conditional_effects.push_back({{1}, {{1, false}, {2, true}}, {}});
    // 1: take the item out of x to elsewhere -- empties {in-x, in-y}: breaks the oneof.
    GroundedAction take;
    take.id = 1;
    take.precondition_rpn = {3};
    take.guaranteed_effects = {{3, false}, {5, true}};
    // 2: build a wall -- falsifies (not wall): breaks the or-clause unless safe is guaranteed.
    GroundedAction build;
    build.id = 2;
    build.guaranteed_effects = {{6, true}};
    problem.actions = {move, take, build};

    analyze_constraints(problem);
    check(problem.constraints_analyzed, "analysis ran");
    check(problem.actions[0].breaks_constraints.empty() &&
          problem.actions[0].conditional_effects[0].breaks_constraints.empty() &&
          problem.actions[0].conditional_effects[1].breaks_constraints.empty(),
          "a move between oneof members keeps the oneof");
    check(problem.actions[1].breaks_constraints == std::vector<int>{1}, "moving an item out of its group breaks that oneof");
    check(problem.actions[2].breaks_constraints == std::vector<int>{2}, "falsifying a literal breaks the or-clause");

    // Deductions.
    PartiallySpecifiedState s(8);
    s.set_known_value(0, false);
    s.set_known_value(1, false);
    check(apply_constraint_deductions(s, problem) && s.is_true(2), "oneof: all false but one -> it is true");

    PartiallySpecifiedState t(8);
    t.set_known_value(3, true);
    check(apply_constraint_deductions(t, problem) && t.is_false(4), "oneof: one true -> the others false");

    PartiallySpecifiedState u(8);
    u.set_known_value(6, true);
    check(apply_constraint_deductions(u, problem) && u.is_true(7), "or-clause: one literal left -> it holds");

    PartiallySpecifiedState v(8);
    v.set_known_value(3, true);
    v.set_known_value(4, true);
    check(!apply_constraint_deductions(v, problem), "two members of a oneof true -> impossible");

    // After `take` the oneof {in-x, in-y} is broken: no deduction from it any more.
    PartiallySpecifiedState w(8);
    w.set_known_value(3, true);
    w.set_known_value(4, false);
    ActionApplier::apply_action(problem.actions[1], w);
    check(w.is_constraint_broken(1), "ActionApplier marks the broken constraint");
    check(apply_constraint_deductions(w, problem) && w.is_false(3) && w.is_false(4),
          "a broken oneof is not used (both members false is fine)");

    // Knowledge loss: `move` with an unknown position makes the positions unknown.
    PartiallySpecifiedState x(8);
    x.set_known_value(2, false);
    ActionApplier::apply_action(problem.actions[0], x);
    check(x.is_unknown(1) && x.is_unknown(2), "an effect with an unknown condition makes its facts unknown");

    std::cout << "All Constraints tests passed." << std::endl;
    return 0;
}
