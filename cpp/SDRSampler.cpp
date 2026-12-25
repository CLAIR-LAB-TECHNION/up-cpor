#include "SDRSampler.hpp"
#include <chrono>
#include <z3++.h>
#include "Z3Manager.hpp"

namespace CPOR {

void SDRSampler::reset_z3_state() {
    g_z3_manager.invalidate();
    g_z3_entailment_manager.invalidate();
}

std::vector<PartiallySpecifiedState> SDRSampler::sample_concrete_states(
    const PartiallySpecifiedState& current_belief,
    const ProblemDef& global_problem,
    int target_sample_count,
    const std::vector<std::vector<int>>& extra_constraints)
{
    std::vector<PartiallySpecifiedState> sampled_states;
    if (target_sample_count <= 0) return sampled_states;

    g_z3_manager.initialize(global_problem);
    z3::context& ctx = g_z3_manager.ctx;
    z3::solver& solver = g_z3_manager.solver;
    const std::vector<z3::expr>& fluent_vars = g_z3_manager.fluent_vars;

    // Everything asserted for this query is removed by the final pop().
    solver.push();
    g_z3_manager.assert_relevant_oneofs(current_belief, global_problem);

    for (const auto& constraint_rpn : extra_constraints) {
        if (!constraint_rpn.empty()) solver.add(g_z3_manager.rpn_to_z3(constraint_rpn));
    }

    for (int i = 0; i < global_problem.total_predicates; ++i) {
        if (!current_belief.is_unknown(i)) {
            solver.add(current_belief.is_true(i) ? fluent_vars[i] : !fluent_vars[i]);
        }
    }

    for (int k = 0; k < target_sample_count; ++k) {
        auto check_start = DebugStats::enabled() ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        z3::check_result result = solver.check();
        if (DebugStats::enabled()) {
            DebugStats::record_z3_call(
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - check_start).count());
        }
        if (result != z3::sat) break;

        z3::model model = solver.get_model();
        PartiallySpecifiedState concrete_state(global_problem.total_predicates);
        // The next world must differ on at least one fact the belief leaves unknown.
        z3::expr_vector differ(ctx);
        for (int i = 0; i < global_problem.total_predicates; ++i) {
            bool is_true = model.eval(fluent_vars[i], true).is_true();
            concrete_state.set_known_value(i, is_true);
            if (current_belief.is_unknown(i)) {
                differ.push_back(is_true ? !fluent_vars[i] : fluent_vars[i]);
            }
        }
        sampled_states.push_back(concrete_state);
        if (differ.empty()) break;  // the belief is fully known: only one world
        solver.add(z3::mk_or(differ));
    }

    solver.pop();
    return sampled_states;
}

} // namespace CPOR
