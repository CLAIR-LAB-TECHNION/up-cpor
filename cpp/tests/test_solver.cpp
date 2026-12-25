// End-to-end tests of both tree-building algorithms (the CPOR loop and the
// exhaustive search): every returned plan is executed in every possible world
// and must reach the goal, with each action applicable when it is executed.
#include <string>
#include "test_helpers.hpp"

namespace {

/**
 * Two sites, each with or without gold (4 worlds, no oneof). Scanning a site
 * observes its gold but drains the battery; recharging needs an empty battery.
 * take-i needs gold at i, skip-i needs no gold at i; either marks site i done.
 * Facts: 0 charged, 1 gold1, 2 gold2, 3 done1, 4 done2. Goal: done1 and done2.
 * A correct plan must recharge between the two scans.
 */
namespace scan {
constexpr int CHARGED = 0, GOLD1 = 1, GOLD2 = 2, DONE1 = 3, DONE2 = 4;

void load() {
    init_problem(5, 0);
    add_initial_fact(CHARGED);
    add_initial_false_fact(DONE1);
    add_initial_false_fact(DONE2);
    int goal[] = {DONE1, DONE2, OP_AND};
    set_goal_rpn(goal, 3);
    set_problem_is_simple(true);

    bridge_add_action(0, {CHARGED}, {{CHARGED, false}}, GOLD1);        // scan 1
    bridge_add_action(1, {CHARGED}, {{CHARGED, false}}, GOLD2);        // scan 2
    bridge_add_action(2, {CHARGED, OP_NOT}, {{CHARGED, true}}, -1);    // recharge
    bridge_add_action(3, {GOLD1}, {{DONE1, true}}, -1);                // take 1
    bridge_add_action(4, {GOLD1, OP_NOT}, {{DONE1, true}}, -1);        // skip 1
    bridge_add_action(5, {GOLD2}, {{DONE2, true}}, -1);                // take 2
    bridge_add_action(6, {GOLD2, OP_NOT}, {{DONE2, true}}, -1);        // skip 2
}
} // namespace scan

void check_mini_unix(bool (*solve)(), const char* name) {
    using namespace mini_unix;
    load();
    std::string prefix(name);
    check(solve(), (prefix + ": a plan is found").c_str());
    check(execute_plan_in_world(world_with({CUR_ROOT, IN_A})), (prefix + ": the plan works when the file is in a").c_str());
    check(execute_plan_in_world(world_with({CUR_ROOT, IN_B})), (prefix + ": the plan works when the file is in b").c_str());
}

void check_scan(bool (*solve)(), const char* name) {
    using namespace scan;
    load();
    std::string prefix(name);
    check(solve(), (prefix + ": a plan is found (sensing with effects)").c_str());
    bool all_worlds = true;
    for (int g1 = 0; g1 < 2; ++g1) {
        for (int g2 = 0; g2 < 2; ++g2) {
            std::vector<int> true_facts{CHARGED};
            if (g1) true_facts.push_back(GOLD1);
            if (g2) true_facts.push_back(GOLD2);
            all_worlds = all_worlds && execute_plan_in_world(world_with(true_facts));
        }
    }
    check(all_worlds, (prefix + ": the plan works in all 4 worlds (it recharges between scans)").c_str());
}

} // namespace

int main() {
    check_mini_unix(solve_native_cpor_loop, "CPOR loop, mini-unix");
    int root_action = get_chosen_action(get_root_node_index());
    check(root_action != mini_unix::MV_A && root_action != mini_unix::MV_B,
          "CPOR loop, mini-unix: the plan does not start with mv");
    check_mini_unix(solve_native, "exhaustive search, mini-unix");

    check_scan(solve_native_cpor_loop, "CPOR loop, scan");
    check_scan(solve_native, "exhaustive search, scan");

    std::cout << "All solver tests passed." << std::endl;
    return 0;
}
