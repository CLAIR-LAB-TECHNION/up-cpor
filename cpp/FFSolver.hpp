#pragma once
#include <vector>
#include "ProblemData.hpp"
#include "State.hpp"

namespace CPOR {

/**
 * @class FFSolver
 * @brief Classical planning on one fully known world: FF first, breadth-first search if FF fails.
 */
class FFSolver {
public:
    /**
     * A plan from `concrete_state` (no unknown facts) to the goal, as action
     * ids; empty if none was found or the state already satisfies the goal.
     * FFBridge::build must have been called for the problem.
     */
    static std::vector<int> search(const PartiallySpecifiedState& concrete_state, const ProblemDef& global_problem);
};

} // namespace CPOR
