#pragma once
#include <z3++.h>
#include <chrono>
#include <stdexcept>
#include <string>
#include <vector>
#include "DebugStats.hpp"
#include "Evaluator.hpp"
#include "ProblemData.hpp"

namespace CPOR {

/**
 * @class Z3Manager
 * @brief Z3 queries over ONE time step: one boolean variable per fact.
 *
 * Used for sampling worlds from a belief (SDRSampler) and for entailment
 * checks of regressed formulas (BeliefState::verify_condition_safely).
 * Reasoning over a whole history (several time steps) is done by Z3BMCManager.
 */
class Z3Manager {
public:
    z3::context ctx;
    z3::solver solver;
    std::vector<z3::expr> fluent_vars;  ///< fluent_vars[i] is fact i
    bool is_initialized;

    Z3Manager() : solver(ctx), is_initialized(false) {}

    /** The Z3 expression of an RPN formula over fluent_vars. */
    z3::expr rpn_to_z3(const std::vector<int>& rpn) {
        std::vector<z3::expr> stack;
        stack.reserve(rpn.size());
        for (int token : rpn) {
            if (token >= 0) {
                stack.push_back(fluent_vars[token]);
            } else if (token == OP_TRUE) {
                stack.push_back(ctx.bool_val(true));
            } else if (token == OP_FALSE) {
                stack.push_back(ctx.bool_val(false));
            } else if (token == OP_NOT) {
                if (stack.empty()) throw std::runtime_error("RPN underflow on OP_NOT during Z3 translation");
                z3::expr a = stack.back(); stack.pop_back();
                stack.push_back(!a);
            } else {
                if (stack.size() < 2) throw std::runtime_error("RPN underflow on binary op during Z3 translation");
                z3::expr right = stack.back(); stack.pop_back();
                z3::expr left = stack.back(); stack.pop_back();
                if (token == OP_AND) stack.push_back(left && right);
                else if (token == OP_OR) stack.push_back(left || right);
                else if (token == OP_EQUALS) stack.push_back(left == right);
                else throw std::runtime_error("Unsupported RPN opcode during Z3 translation");
            }
        }
        if (stack.size() != 1) throw std::runtime_error("Malformed RPN passed to Z3 translation");
        return stack.back();
    }

    /** Discards the variables and axioms of the previous problem. Called whenever a problem is loaded. */
    void invalidate() {
        if (!is_initialized) return;
        solver.reset();
        fluent_vars.clear();
        is_initialized = false;
    }

    /**
     * Creates the fact variables (once per problem). With `assert_deadends`,
     * "no dead-end formula holds" is added as a permanent axiom: right for
     * sampling, wrong for entailment queries about dead ends.
     */
    void initialize(const ProblemDef& problem, bool assert_deadends = true) {
        if (is_initialized) return;
        fluent_vars.reserve(problem.total_predicates);
        for (int i = 0; i < problem.total_predicates; ++i) {
            std::string var_name = "f_" + std::to_string(i);
            fluent_vars.push_back(ctx.bool_const(var_name.c_str()));
        }
        if (assert_deadends) {
            for (const auto& deadend_rpn : problem.deadend_rpns) {
                if (deadend_rpn.empty()) continue;
                solver.add(!rpn_to_z3(deadend_rpn));
            }
        }
        is_initialized = true;
    }

    /**
     * Asserts the initial-state constraints that still hold in `belief`
     * (call inside a push()/pop() scope). For an analyzed problem these are
     * the unbroken oneofs and or-clauses (Constraints.hpp). For a hand-built,
     * unanalyzed problem, a oneof is skipped when the belief shows it no
     * longer applies (all members false) or is contradictory.
     */
    void assert_relevant_oneofs(const PartiallySpecifiedState& belief, const ProblemDef& problem) {
        const int n_oneof = static_cast<int>(problem.oneofs.size());
        if (problem.constraints_analyzed) {
            for (int g = 0; g < n_oneof; ++g) {
                if (belief.is_constraint_broken(g) || problem.oneofs[g].empty()) continue;
                z3::expr_vector group_vars(ctx);
                for (int fluent_id : problem.oneofs[g]) group_vars.push_back(fluent_vars[fluent_id]);
                solver.add(z3::mk_or(group_vars));
                if (group_vars.size() > 1) solver.add(z3::atmost(group_vars, 1));
            }
            for (size_t c = 0; c < problem.or_clauses.size(); ++c) {
                if (belief.is_constraint_broken(n_oneof + static_cast<int>(c))) continue;
                z3::expr_vector lits(ctx);
                for (const auto& lit : problem.or_clauses[c]) {
                    lits.push_back(lit.second ? fluent_vars[lit.first] : !fluent_vars[lit.first]);
                }
                if (!lits.empty()) solver.add(z3::mk_or(lits));
            }
            return;
        }
        for (const auto& oneof_group : problem.oneofs) {
            if (oneof_group.empty()) continue;
            int known_true_count = 0;
            int known_false_count = 0;
            for (int fluent_id : oneof_group) {
                if (belief.is_true(fluent_id)) known_true_count++;
                else if (belief.is_false(fluent_id)) known_false_count++;
            }
            if (known_false_count == static_cast<int>(oneof_group.size()) || known_true_count > 1) {
                continue;
            }
            z3::expr_vector group_vars(ctx);
            for (int fluent_id : oneof_group) group_vars.push_back(fluent_vars[fluent_id]);
            solver.add(z3::mk_or(group_vars));
            for (size_t i = 0; i < oneof_group.size(); ++i) {
                for (size_t j = i + 1; j < oneof_group.size(); ++j) {
                    solver.add(!(fluent_vars[oneof_group[i]] && fluent_vars[oneof_group[j]]));
                }
            }
        }
    }

    /**
     * Whether `rpn` holds in every world consistent with `belief`'s known
     * facts, the constraints that still hold, and `extra_constraints`
     * (formulas over the same facts): that is, whether those plus NOT rpn
     * are unsatisfiable. Z3 giving up counts as "not entailed".
     */
    bool formula_is_entailed(const std::vector<int>& rpn, const PartiallySpecifiedState& belief, const ProblemDef& problem,
                             const std::vector<std::vector<int>>& extra_constraints = {}) {
        if (rpn.empty()) return true;
        initialize(problem, /*assert_deadends=*/false);

        solver.push();
        assert_relevant_oneofs(belief, problem);
        for (int i = 0; i < problem.total_predicates; ++i) {
            if (!belief.is_unknown(i)) {
                if (belief.is_true(i)) solver.add(fluent_vars[i]);
                else solver.add(!fluent_vars[i]);
            }
        }
        for (const auto& constraint_rpn : extra_constraints) {
            if (!constraint_rpn.empty()) solver.add(rpn_to_z3(constraint_rpn));
        }
        solver.add(!rpn_to_z3(rpn));
        auto start = DebugStats::enabled() ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        z3::check_result result = solver.check();
        if (DebugStats::enabled()) {
            DebugStats::record_z3_call(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
        solver.pop();
        return result == z3::unsat;
    }
};

/** Per-thread instance for sampling (dead-end axioms asserted). */
inline thread_local Z3Manager g_z3_manager;

/** Per-thread instance for entailment queries (no dead-end axioms). */
inline thread_local Z3Manager g_z3_entailment_manager;

} // namespace CPOR
