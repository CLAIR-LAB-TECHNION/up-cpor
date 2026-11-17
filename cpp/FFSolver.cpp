#include "FFSolver.hpp"
#include "BFSSolver.hpp"
#include "FFBridge.hpp"

namespace CPOR {

// FF can report "no plan" where one exists (its enforced hill-climbing and
// best-first search are not complete on every domain with many conditional
// effects), so an empty FF result falls back to breadth-first search.
std::vector<int> FFSolver::search(const PartiallySpecifiedState& concrete_state, const ProblemDef& global_problem) {
    if (FFBridge::is_available()) {
        std::vector<int> plan = FFBridge::search(concrete_state);
        if (!plan.empty()) return plan;
    }
    return BFSSolver::solve(concrete_state, global_problem, /*max_expansions=*/100000, /*verbose=*/false);
}

} // namespace CPOR
