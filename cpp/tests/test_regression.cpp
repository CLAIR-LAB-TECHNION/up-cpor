// Regression-based reasoning (RegressionEngine, BeliefState::verify_condition_safely)
// on a three-room localization toy:
//   facts 0 ok, 1..3 at(room), 4 free-a, 5 free-b; oneof over the rooms.
//   `checking` sets ok and, if (not ok) and at(room), sets free-a/free-b; rooms 1
//   and 2 give free-a = true, room 3 gives free-a = false. `sense` observes free-a.
// After checking and observing free-a = true, the robot is provably not in room 3,
// while rooms 1 and 2 remain possible.
#include "../BeliefState.hpp"
#include "../Regression.hpp"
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

    problem.actions = {checking, sense};
}
} // namespace

int main() {
    load_toy();
    const ProblemDef& problem = get_global_problem();

    PartiallySpecifiedState s0(6);
    s0.set_known_value(OK, false);
    BeliefState belief(s0);

    PartiallySpecifiedState s1 = s0;
    ActionApplier::apply_action(problem.actions[0], s1);
    check(s1.is_true(OK), "checking sets ok");
    check(s1.is_unknown(FREE_A), "free-a is unknown after checking (the room is unknown)");
    belief.apply_forward_action(0, s1);

    PartiallySpecifiedState s2 = s1;
    s2.set_known_value(FREE_A, true);
    belief.apply_forward_action(1, s2);

    check(belief.verify_condition_safely(RegressionEngine::negate_rpn({AT3}), problem),
          "regression proves the robot is not in room 3");
    check(!belief.verify_condition_safely({AT1}, problem) &&
          !belief.verify_condition_safely(RegressionEngine::negate_rpn({AT1}), problem),
          "rooms 1 and 2 remain possible");

    // Regression through one action, directly.
    std::vector<int> regressed = RegressionEngine::regress_rpn({OK}, problem.actions[0], s0);
    check(regressed == std::vector<int>{OP_TRUE}, "an unconditional effect regresses to TRUE");

    std::cout << "All Regression tests passed." << std::endl;
    return 0;
}
