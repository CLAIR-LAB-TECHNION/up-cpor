#pragma once
#include <vector>
#include "ProblemData.hpp"
#include "State.hpp"

namespace CPOR {

/**
 * @class SDRSampler
 * @brief Samples fully known worlds consistent with a single belief, with Z3.
 *
 * Only the belief itself and the constraints that still hold are used; the
 * planner samples from the whole history instead (BeliefState::sample_current_worlds).
 */
class SDRSampler {
public:
    /**
     * Up to `target_sample_count` distinct worlds (every fact known) that agree
     * with `current_belief`'s known facts, satisfy the problem's still-valid
     * constraints and dead-end axioms, and satisfy `extra_constraints`
     * (additional RPN formulas). Each new world differs from the previous ones
     * on at least one fact the belief leaves unknown.
     */
    static std::vector<PartiallySpecifiedState> sample_concrete_states(
        const PartiallySpecifiedState& current_belief,
        const ProblemDef& global_problem,
        int target_sample_count,
        const std::vector<std::vector<int>>& extra_constraints = {}
    );

    /** Discards this thread's Z3 state for the previous problem. Called whenever a problem is loaded. */
    static void reset_z3_state();
};

} // namespace CPOR
