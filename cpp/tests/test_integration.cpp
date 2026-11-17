// The C interface (native_bridge.h), as Python uses it: loading a problem,
// the simulator, and the plan-tree getters.
#include "test_helpers.hpp"

int main() {
    using namespace mini_unix;

    // Loading.
    load();
    const ProblemDef& problem = get_global_problem();
    check(problem.total_predicates == 6 && problem.actions.size() == 8, "facts and actions loaded");
    check(problem.oneofs.size() == 1 && problem.oneofs[0] == std::vector<int>{IN_A, IN_B}, "oneof loaded");
    check(problem.actions[MV_A].precondition_rpn == std::vector<int>{CUR_A, IN_A, OP_AND}, "precondition loaded");
    check(problem.actions[LS_A].observe_predicate_id == IN_A, "observed fact loaded");

    int cond[] = {CUR_A};
    int facts[] = {IN_ROOT};
    uint8_t values[] = {1};
    add_conditional_effect_to_action(CD_UP_A, cond, 1, facts, values, 1);
    check(problem.actions[CD_UP_A].conditional_effects.size() == 1, "conditional effect loaded");

    int clause_facts[] = {IN_A, IN_B};
    uint8_t clause_values[] = {1, 1};
    add_or_clause(clause_facts, clause_values, 2);
    check(problem.or_clauses.size() == 1 && problem.or_clauses[0][1] == std::make_pair(IN_B, true), "or-clause loaded");

    // The simulator: a hidden world where the file is in exactly one directory.
    load();
    check(sim_session_init(), "the simulator picks a hidden world");
    bool in_a = sim_get_fact_value(IN_A) == 1;
    bool in_b = sim_get_fact_value(IN_B) == 1;
    check(in_a != in_b, "the hidden world satisfies the oneof");
    check(!sim_apply_action(MV_A), "an inapplicable action is rejected");
    check(sim_apply_action(in_a ? CD_DOWN_A : CD_DOWN_B), "an applicable action is applied");
    check(sim_apply_action(in_a ? MV_A : MV_B), "mv from the right directory");
    check(sim_is_goal_reached(), "the goal is reached in the hidden world");
    check(sim_get_fact_value(99) == -1, "an invalid fact id reads -1");
    sim_session_destroy();
    check(sim_get_fact_value(IN_ROOT) == -1, "no session after destroy");

    // Node getters reject invalid indices.
    check(get_chosen_action(-1) == -1 && get_single_child(123456) == -1 && get_node_is_solved(-5) == 0,
          "invalid node indices are rejected");

    // A second, larger problem replaces the first one cleanly.
    init_problem(130, 0);
    check(get_global_problem().total_predicates == 130 && get_global_problem().actions.empty(),
          "init_problem clears the previous problem");

    std::cout << "All integration tests passed." << std::endl;
    return 0;
}
