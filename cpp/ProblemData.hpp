#pragma once
#include <cstdint>
#include <utility>
#include <vector>

/**
 * @file ProblemData.hpp
 * @brief The grounded planning problem as plain data.
 *
 * Facts are integers 0..total_predicates-1. Formulas (preconditions, effect
 * conditions, the goal) are Reverse Polish Notation integer arrays: a
 * non-negative token is a fact id, a negative token is an operator (see the
 * OP_* constants in Evaluator.hpp). Python builds this data in
 * up_cpor/problem_grounder.py and loads it through native_bridge.cpp.
 */

/** Arithmetic of a numeric effect. */
enum class NumericOp {
    ASSIGN = 0,
    INCREASE = 1,
    DECREASE = 2
};

/** An effect on a numeric function. */
struct NumericEffect {
    int function_id;
    NumericOp op;
    double value;
};

/** Effects that happen only when `condition_rpn` holds before the action. */
struct ConditionalEffect {
    std::vector<int> condition_rpn;
    std::vector<std::pair<int, bool>> effects;  ///< (fact id, new value)

    /** Initial-state constraints this effect may falsify when it fires (filled by analyze_constraints). */
    std::vector<int> breaks_constraints{};
};

/** A fully grounded action. Its id equals its index in ProblemDef::actions. */
struct GroundedAction {
    int id{0};

    std::vector<int> precondition_rpn{};

    std::vector<std::pair<int, bool>> guaranteed_effects{};  ///< (fact id, new value), unconditional
    std::vector<ConditionalEffect> conditional_effects{};
    std::vector<NumericEffect> numeric_effects{};
    std::vector<int> non_deterministic_effects{};            ///< facts that become unknown

    /** The fact a sensing action observes; -1 for a classical action. */
    int observe_predicate_id{-1};

    /** Initial-state constraints the unconditional effects may falsify (filled by analyze_constraints). */
    std::vector<int> breaks_constraints{};

    /** True if the action changes any fact. */
    bool has_effects() const {
        return !guaranteed_effects.empty() || !conditional_effects.empty() || !non_deterministic_effects.empty();
    }

    /** True if some effect of this action, conditional or not, may write `fact`. */
    bool may_write(int fact) const {
        for (const auto& e : guaranteed_effects) if (e.first == fact) return true;
        for (int f : non_deterministic_effects) if (f == fact) return true;
        for (const auto& ce : conditional_effects)
            for (const auto& e : ce.effects) if (e.first == fact) return true;
        return false;
    }
};

/** The whole contingent planning problem. */
struct ProblemDef {
    int total_predicates{0};
    int total_functions{0};

    /** Facts known true / known false initially. Facts in neither list are unknown. */
    std::vector<int> initial_true_facts{};
    std::vector<int> initial_false_facts{};
    std::vector<std::pair<int, double>> initial_function_values{};

    std::vector<int> goal_rpn{};
    std::vector<GroundedAction> actions{};

    /**
     * Initial-state constraints. Each oneof group says "exactly one of these
     * facts is true"; each or-clause is a list of (fact id, value) literals of
     * which at least one holds. Both describe the INITIAL state only: whether a
     * later belief may still use one is tracked per belief (see
     * PartiallySpecifiedState::broken_constraints and Constraints.hpp).
     *
     * Constraint ids: oneof g has id g; or-clause c has id oneofs.size() + c.
     */
    std::vector<std::vector<int>> oneofs{};
    std::vector<std::vector<std::pair<int, bool>>> or_clauses{};

    /**
     * Set by analyze_constraints() once breaks_constraints is filled for every
     * action. Problems built by hand without that analysis (unit tests) treat
     * every oneof as always valid and ignore or-clauses.
     */
    bool constraints_analyzed{false};

    /** Bits of the state compared by equality and hashing (all ones in practice). */
    std::vector<uint64_t> comparable_mask{};

    /** Dead-end formulas: a state where one of them holds can never reach the goal. */
    std::vector<std::vector<int>> deadend_rpns{};

    /**
     * True when no action has a conditional effect (Domain.IsSimple in the
     * C# CPOR engine). Plan Graph Compaction is enabled only then. Defaults to
     * false (compaction off).
     */
    bool is_simple{false};
};

/** The problem currently loaded (one per process). */
inline ProblemDef& get_global_problem() {
    static ProblemDef instance;
    return instance;
}

/** Replaces the loaded problem with an empty one. */
inline void reset_global_problem() {
    get_global_problem() = ProblemDef();
}
