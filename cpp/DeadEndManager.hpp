#pragma once
#include <unordered_set>
#include "Evaluator.hpp"
#include "ProblemData.hpp"
#include "State.hpp"

/**
 * @file DeadEndManager.hpp
 * @brief Checks a belief against the problem's dead-end formulas.
 */
namespace CPOR {

enum class DeadEndStatus {
    SAFE,   ///< no dead-end formula can hold
    FATAL,  ///< some dead-end formula is known to hold
    MAYBE   ///< some dead-end formula is unknown
};

class DeadEndManager {
private:
    /** Beliefs already found FATAL. */
    static inline std::unordered_set<PartiallySpecifiedState, StateHasher> dead_end_cache;

public:
    /** Clears the cache; must be called whenever a new problem is loaded. */
    static void reset_for_new_problem() {
        dead_end_cache.clear();
    }

    static DeadEndStatus check_dead_ends(const PartiallySpecifiedState& state) {
        if (dead_end_cache.find(state) != dead_end_cache.end()) {
            return DeadEndStatus::FATAL;
        }
        bool maybe_dead_end = false;
        for (const auto& rpn : get_global_problem().deadend_rpns) {
            uint8_t result = Evaluator::evaluate_rpn_raw(rpn, state);
            if (result == VAL_TRUE) {
                dead_end_cache.insert(state);
                return DeadEndStatus::FATAL;
            }
            if (result == VAL_UNKNOWN) {
                maybe_dead_end = true;
            }
        }
        return maybe_dead_end ? DeadEndStatus::MAYBE : DeadEndStatus::SAFE;
    }
};

} // namespace CPOR
