// The online SDR planner (SDRPlanner): world sampling, dead-end handling, the
// loop guard, and complete online episodes through the C interface.
#include <string>
#include "../BeliefState.hpp"
#include "../SDRPlanner.hpp"
#include "../SDRSampler.hpp"
#include "test_helpers.hpp"

using namespace CPOR;

namespace {

// --- A small hand-built problem: two locations, a door that may be open -----
// Facts: 0 at-a, 1 at-b, 2 door-open, 3 has-key, 4 goal.
// Actions: 0 move a->b (if the door is open, the goal is reached), 1 sense the
// door (at a), 2 move b->a. Dead end: door closed and no key.
constexpr int AT_A = 0, AT_B = 1, DOOR_OPEN = 2, HAS_KEY = 3, GOAL = 4;

void load_door_problem() {
    ProblemDef& problem = fresh_problem(5);
    GroundedAction move_a_b;
    move_a_b.id = 0;
    move_a_b.precondition_rpn = {AT_A};
    move_a_b.guaranteed_effects = {{AT_A, false}, {AT_B, true}};
    move_a_b.conditional_effects.push_back({{DOOR_OPEN}, {{GOAL, true}}, {}});
    GroundedAction sense_door;
    sense_door.id = 1;
    sense_door.observe_predicate_id = DOOR_OPEN;
    sense_door.precondition_rpn = {AT_A};
    GroundedAction move_b_a;
    move_b_a.id = 2;
    move_b_a.precondition_rpn = {AT_B};
    move_b_a.guaranteed_effects = {{AT_B, false}, {AT_A, true}};
    problem.actions = {move_a_b, sense_door, move_b_a};
    problem.deadend_rpns.push_back({DOOR_OPEN, OP_NOT, HAS_KEY, OP_NOT, OP_AND});
    problem.goal_rpn = {GOAL};
}

/** Runs one online episode through the C interface against a fully known world. */
bool run_online_episode(PartiallySpecifiedState world, int max_steps = 60) {
    const ProblemDef& problem = get_global_problem();
    sdr_session_init();
    bool reached = false;
    for (int step = 0; step < max_steps; ++step) {
        int a = sdr_get_next_action();
        if (a == -1) { reached = Evaluator::evaluate(problem.goal_rpn, world, EvalMode::PESSIMISTIC); break; }
        if (a < 0) break;
        const GroundedAction& action = problem.actions[a];
        if (!Evaluator::evaluate(action.precondition_rpn, world, EvalMode::PESSIMISTIC)) break;
        ActionApplier::apply_action(action, world);
        if (action.observe_predicate_id != -1) sdr_apply_observation(world.is_true(action.observe_predicate_id));
    }
    sdr_session_destroy();
    return reached;
}

/** medpks-like (see test_translation.cpp), loaded for an online session. */
void load_medpks() {
    init_problem(5, 0);
    ProblemDef& problem = get_global_problem();
    problem.initial_false_facts = {2, 3, 4};
    problem.oneofs = {{0, 1}};
    problem.goal_rpn = {3, 4, OP_NOT, OP_AND};
    GroundedAction stain;
    stain.id = 0;
    stain.conditional_effects.push_back({{0}, {{2, true}}, {}});
    GroundedAction inspect;
    inspect.id = 1;
    inspect.observe_predicate_id = 2;
    GroundedAction medicate1;
    medicate1.id = 2;
    medicate1.precondition_rpn = {4, OP_NOT};
    medicate1.conditional_effects.push_back({{0}, {{3, true}}, {}});
    medicate1.conditional_effects.push_back({{0, OP_NOT}, {{4, true}}, {}});
    GroundedAction medicate2;
    medicate2.id = 3;
    medicate2.precondition_rpn = {4, OP_NOT};
    medicate2.conditional_effects.push_back({{1}, {{3, true}}, {}});
    medicate2.conditional_effects.push_back({{1, OP_NOT}, {{4, true}}, {}});
    problem.actions = {stain, inspect, medicate1, medicate2};
}

} // namespace

int main() {
    // Sampling respects the oneofs.
    load_door_problem();
    get_global_problem().oneofs.push_back({DOOR_OPEN, HAS_KEY});
    PartiallySpecifiedState s0(5);
    s0.set_known_value(AT_A, true);
    auto samples = SDRSampler::sample_concrete_states(s0, get_global_problem(), 5);
    bool all_xor = !samples.empty();
    for (const auto& sample : samples) all_xor = all_xor && (sample.is_true(DOOR_OPEN) != sample.is_true(HAS_KEY));
    check(all_xor, "sampled worlds satisfy the oneof");
    get_global_problem().oneofs.clear();

    // Regression through a conditional effect whose condition was known.
    PartiallySpecifiedState known_open(5);
    known_open.set_known_value(AT_A, true);
    known_open.set_known_value(DOOR_OPEN, true);
    BeliefState belief(known_open);
    PartiallySpecifiedState after = known_open;
    ActionApplier::apply_action(get_global_problem().actions[0], after);
    belief.apply_forward_action(0, after);
    check(belief.verify_condition_safely({GOAL}, get_global_problem()), "a conditional effect that fired is proved");

    // A possible dead end (door unknown, no key) makes the planner sense the door first.
    PartiallySpecifiedState maybe_dead(5);
    maybe_dead.set_known_value(AT_A, true);
    maybe_dead.set_known_value(HAS_KEY, false);
    SDRPlanner deadend_planner(maybe_dead, get_global_problem());
    check(deadend_planner.get_next_action() == 1, "a possible dead end is resolved by sensing");

    // The loop guard: leaving the same belief a third time forces a sensing action.
    PartiallySpecifiedState with_key(5);
    with_key.set_known_value(AT_A, true);
    with_key.set_known_value(HAS_KEY, true);
    SDRPlanner loop_planner(with_key, get_global_problem());
    bool round_trips = true;
    for (int round = 0; round < 3; ++round) {
        loop_planner.set_plan_queue({0});
        round_trips = round_trips && loop_planner.get_next_action() == 0;
        loop_planner.set_plan_queue({2});
        round_trips = round_trips && loop_planner.get_next_action() == 2;
    }
    check(round_trips, "returning to a belief is allowed");
    loop_planner.set_plan_queue({0});
    check(loop_planner.get_next_action() == 1, "a repeated loop forces a sensing action");

    // Complete online episodes.
    {
        using namespace mini_unix;
        load();
        check(run_online_episode(world_with({CUR_ROOT, IN_A})), "online mini-unix: file in a");
        load();
        check(run_online_episode(world_with({CUR_ROOT, IN_B})), "online mini-unix: file in b");
    }
    load_medpks();
    check(run_online_episode(world_with({0})), "online medpks: illness 1, the patient is cured and alive");
    load_medpks();
    check(run_online_episode(world_with({1})), "online medpks: illness 2, the patient is cured and alive");

    std::cout << "All SDR tests passed." << std::endl;
    return 0;
}
