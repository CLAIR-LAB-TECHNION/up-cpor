#pragma once
#include <z3++.h>
#include <chrono>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "DebugStats.hpp"
#include "Evaluator.hpp"
#include "ProblemData.hpp"
#include "State.hpp"

namespace CPOR {

/**
 * @class Z3BMCManager
 * @brief The history of a node as a Z3 formula (bounded model checking).
 *
 * Every node of a search tree (or every step of a history) gets a row of Z3
 * variables, one per fact, meaning "the value of the fact at this node". A
 * node's assertions are its parent's assertions plus:
 *  - the transition of the action leading to it (exactly ActionApplier's
 *    semantics, see append_transition);
 *  - the facts newly known in its belief (observations and deductions).
 * The root holds the initial belief and every initial constraint (oneofs and
 * or-clauses); they are asserted only there, since they describe the initial
 * state. A model of a node's assertions is an initial world together with its
 * progression to that node, so every query is answered relative to the whole
 * history.
 *
 * Facts an action doesn't touch reuse the parent's variable, so a node adds
 * only O(facts it touches) assertions. All expressions live in one context;
 * copying a parent's assertion list copies handles, not formulas.
 *
 * Two ways to query:
 *  - the path solver (enter_node / exit_node / is_impossible / is_rpn_impossible
 *    / extend_and_sample): one incremental solver following the exhaustive
 *    search's recursion, pushing one scope per node;
 *  - throwaway solvers (rpn_impossible_at / sample_at), used for a single
 *    linear history (BeliefState).
 */
class Z3BMCManager {
public:
    explicit Z3BMCManager(int total_predicates)
        : total_predicates_(total_predicates), path_solver_(ctx_) {}

    bool has(int node_idx) const { return vars_by_node_.find(node_idx) != vars_by_node_.end(); }

    /**
     * Frees a node's variables and assertions after its search has returned.
     * A node needed again is rebuilt identically (CPORSolver::ensure_node_bmc).
     */
    void evict(int node_idx) {
        vars_by_node_.erase(node_idx);
        assertions_by_node_.erase(node_idx);
        DebugStats::record_bmc_eviction();
    }

    /** Registers the root: its known facts and every initial constraint. */
    void build_root(int node_idx, const PartiallySpecifiedState& initial_state, const ProblemDef& problem) {
        std::vector<z3::expr> row = fresh_var_row(node_idx);
        std::vector<z3::expr> assertions;
        for (int f = 0; f < total_predicates_; ++f) {
            if (!initial_state.is_unknown(f)) {
                assertions.push_back(initial_state.is_true(f) ? row[f] : !row[f]);
            }
        }
        for (const auto& group : problem.oneofs) {
            if (group.empty()) continue;
            z3::expr_vector group_vars(ctx_);
            for (int fluent_id : group) group_vars.push_back(row[fluent_id]);
            assertions.push_back(z3::mk_or(group_vars));
            if (group.size() > 1) assertions.push_back(z3::atmost(group_vars, 1));
        }
        for (const auto& clause : problem.or_clauses) {
            z3::expr_vector lits(ctx_);
            for (const auto& lit : clause) lits.push_back(lit.second ? row[lit.first] : !row[lit.first]);
            if (!lits.empty()) assertions.push_back(z3::mk_or(lits));
        }
        vars_by_node_.emplace(node_idx, std::move(row));
        assertions_by_node_.emplace(node_idx, std::move(assertions));
    }

    /**
     * Registers `node_idx` as the child of `parent_idx` (already registered)
     * through `action`, with belief `next_state`. When `prev_state` (the
     * parent's belief) is given, a known fact is asserted only if it is new at
     * this node (the action touched it, or the parent didn't know it);
     * otherwise every known fact is asserted.
     */
    void build_child(int node_idx, int parent_idx, const GroundedAction& action,
                     const PartiallySpecifiedState& next_state, const ProblemDef& problem,
                     const PartiallySpecifiedState* prev_state = nullptr) {
        const std::vector<z3::expr>& parent_row = vars_by_node_.at(parent_idx);
        std::unordered_set<int> touched = compute_touched(action);

        std::vector<z3::expr> row;
        row.reserve(total_predicates_);
        for (int f = 0; f < total_predicates_; ++f) {
            row.push_back(touched.count(f) ? fresh_var(node_idx, f) : parent_row[f]);
        }

        std::vector<z3::expr> assertions = assertions_by_node_.at(parent_idx);
        append_transition(assertions, parent_row, row, action, problem);
        for (int f = 0; f < total_predicates_; ++f) {
            if (next_state.is_unknown(f)) continue;
            if (prev_state != nullptr && !touched.count(f) && !prev_state->is_unknown(f) &&
                prev_state->is_true(f) == next_state.is_true(f)) {
                continue;
            }
            assertions.push_back(next_state.is_true(f) ? row[f] : !row[f]);
        }

        vars_by_node_.emplace(node_idx, std::move(row));
        assertions_by_node_.emplace(node_idx, std::move(assertions));
    }

    /**
     * Makes the path solver hold `node_idx`'s assertions. If its parent is the
     * current top, only the node's own new assertions are pushed in one new
     * scope; otherwise the solver is reset and the full list is pushed. Must be
     * paired with exit_node() (CPORSolver uses an RAII guard).
     */
    void enter_node(int node_idx, int parent_idx) {
        auto start = DebugStats::enabled() ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        const auto& my_assertions = assertions_by_node_.at(node_idx);
        long added = 0;
        if (parent_idx != -1 && current_top_ == parent_idx) {
            size_t parent_size = assertions_by_node_.at(parent_idx).size();
            path_solver_.push();
            for (size_t k = parent_size; k < my_assertions.size(); ++k) path_solver_.add(my_assertions[k]);
            added = static_cast<long>(my_assertions.size() - parent_size);
        } else {
            path_solver_.reset();
            path_solver_.push();
            for (const auto& e : my_assertions) path_solver_.add(e);
            added = static_cast<long>(my_assertions.size());
            path_stack_.clear();
        }
        if (DebugStats::enabled()) {
            DebugStats::record_bmc_readd(
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(), added);
        }
        path_stack_.push_back(node_idx);
        current_top_ = node_idx;
    }

    /** Pops the scope pushed by the matching enter_node(). */
    void exit_node() {
        path_solver_.pop();
        path_stack_.pop_back();
        current_top_ = path_stack_.empty() ? -1 : path_stack_.back();
    }

    /** Whether fact = value is impossible at `node_idx` (the current path top). Memoized. */
    bool is_impossible(int node_idx, int fact_id, bool desired_value) {
        require_top(node_idx, "is_impossible");
        int64_t key = (static_cast<int64_t>(node_idx) << 32) | (static_cast<int64_t>(fact_id) << 1) | (desired_value ? 1 : 0);
        auto it = impossible_cache_.find(key);
        if (it != impossible_cache_.end()) return it->second;

        path_solver_.push();
        path_solver_.add(vars_by_node_.at(node_idx)[fact_id] == ctx_.bool_val(desired_value));
        bool result = timed_check(path_solver_) == z3::unsat;
        path_solver_.pop();
        impossible_cache_.emplace(key, result);
        return result;
    }

    /** Whether `rpn` can never hold at `node_idx` (the current path top). */
    bool is_rpn_impossible(int node_idx, const std::vector<int>& rpn) {
        require_top(node_idx, "is_rpn_impossible");
        path_solver_.push();
        path_solver_.add(rpn_to_z3_with(rpn, vars_by_node_.at(node_idx)));
        bool result = timed_check(path_solver_) == z3::unsat;
        path_solver_.pop();
        return result;
    }

    /**
     * A fully known world consistent with `node_idx`'s history (the current
     * path top) followed by `action` with resulting belief `next_state`, or
     * nullopt if there is none. Nothing is registered.
     */
    std::optional<PartiallySpecifiedState> extend_and_sample(int node_idx, const GroundedAction& action,
                                                             const PartiallySpecifiedState& next_state,
                                                             const ProblemDef& problem) {
        require_top(node_idx, "extend_and_sample");
        const std::vector<z3::expr>& before = vars_by_node_.at(node_idx);
        std::unordered_set<int> touched = compute_touched(action);
        std::vector<z3::expr> row;
        row.reserve(total_predicates_);
        for (int f = 0; f < total_predicates_; ++f) {
            row.push_back(touched.count(f) ? fresh_scratch_var(f) : before[f]);
        }

        path_solver_.push();
        std::vector<z3::expr> transition;
        append_transition(transition, before, row, action, problem);
        for (const auto& e : transition) path_solver_.add(e);
        for (int f = 0; f < total_predicates_; ++f) {
            if (!next_state.is_unknown(f)) path_solver_.add(next_state.is_true(f) ? row[f] : !row[f]);
        }

        std::optional<PartiallySpecifiedState> result;
        if (timed_check(path_solver_) == z3::sat) {
            z3::model model = path_solver_.get_model();
            PartiallySpecifiedState concrete(problem.total_predicates);
            for (int f = 0; f < total_predicates_; ++f) {
                concrete.set_known_value(f, model.eval(row[f], true).is_true());
            }
            result = concrete;
        }
        path_solver_.pop();
        return result;
    }

    /** Whether `rpn` can never hold at `node_idx` (own solver; no enter_node needed). */
    bool rpn_impossible_at(int node_idx, const std::vector<int>& rpn) {
        auto vit = vars_by_node_.find(node_idx);
        auto ait = assertions_by_node_.find(node_idx);
        if (vit == vars_by_node_.end() || ait == assertions_by_node_.end()) return false;
        z3::solver s(ctx_);
        for (const auto& e : ait->second) s.add(e);
        s.add(rpn_to_z3_with(rpn, vit->second));
        return s.check() == z3::unsat;
    }

    /**
     * Up to `k` distinct fully known worlds at `node_idx` consistent with its
     * history (own solver; no enter_node needed), satisfying `extra_rpn` if
     * given. Each new world differs from the previous ones on a fact `belief`
     * leaves unknown.
     */
    std::vector<PartiallySpecifiedState> sample_at(int node_idx, const PartiallySpecifiedState& belief, int k,
                                                   const std::vector<int>* extra_rpn = nullptr) {
        std::vector<PartiallySpecifiedState> out;
        auto vit = vars_by_node_.find(node_idx);
        auto ait = assertions_by_node_.find(node_idx);
        if (vit == vars_by_node_.end() || ait == assertions_by_node_.end() || k <= 0) return out;
        const std::vector<z3::expr>& vars = vit->second;
        z3::solver s(ctx_);
        for (const auto& e : ait->second) s.add(e);
        if (extra_rpn != nullptr && !extra_rpn->empty()) s.add(rpn_to_z3_with(*extra_rpn, vars));
        for (int i = 0; i < k; ++i) {
            if (s.check() != z3::sat) break;
            z3::model m = s.get_model();
            PartiallySpecifiedState w(total_predicates_);
            z3::expr_vector differ(ctx_);
            for (int f = 0; f < total_predicates_; ++f) {
                bool v = m.eval(vars[f], true).is_true();
                w.set_known_value(f, v);
                if (belief.is_unknown(f)) differ.push_back(v ? !vars[f] : vars[f]);
            }
            out.push_back(std::move(w));
            if (differ.empty()) break;
            s.add(z3::mk_or(differ));
        }
        return out;
    }

private:
    z3::context ctx_;
    int total_predicates_;
    std::unordered_map<int, std::vector<z3::expr>> vars_by_node_;        ///< [node][fact] -> variable
    std::unordered_map<int, std::vector<z3::expr>> assertions_by_node_;  ///< cumulative: ancestors' + own
    std::unordered_map<int64_t, bool> impossible_cache_;                 ///< (node, fact, value) -> answer

    z3::solver path_solver_;
    std::vector<int> path_stack_;  ///< path_stack_[i]: the node that pushed scope i
    int current_top_ = -1;
    int scratch_counter_ = 0;

    void require_top(int node_idx, const char* who) const {
        if (node_idx != current_top_) {
            throw std::runtime_error(std::string("Z3BMCManager::") + who + ": node is not the current path top (call enter_node first)");
        }
    }

    z3::check_result timed_check(z3::solver& solver) {
        auto start = DebugStats::enabled() ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        z3::check_result result = solver.check();
        if (DebugStats::enabled()) {
            DebugStats::record_bmc_check(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
        return result;
    }

    std::vector<z3::expr> fresh_var_row(int node_idx) {
        std::vector<z3::expr> row;
        row.reserve(total_predicates_);
        for (int f = 0; f < total_predicates_; ++f) row.push_back(fresh_var(node_idx, f));
        return row;
    }

    z3::expr fresh_var(int node_idx, int fact_id) {
        std::string name = "bmc_n" + std::to_string(node_idx) + "_f" + std::to_string(fact_id);
        return ctx_.bool_const(name.c_str());
    }

    z3::expr fresh_scratch_var(int fact_id) {
        std::string name = "bmc_scratch" + std::to_string(scratch_counter_++) + "_f" + std::to_string(fact_id);
        return ctx_.bool_const(name.c_str());
    }

    /** Facts the action may write. */
    static std::unordered_set<int> compute_touched(const GroundedAction& action) {
        std::unordered_set<int> touched;
        for (const auto& eff : action.guaranteed_effects) touched.insert(eff.first);
        for (const auto& ce : action.conditional_effects) {
            for (const auto& eff : ce.effects) touched.insert(eff.first);
        }
        for (int nd_fact : action.non_deterministic_effects) touched.insert(nd_fact);
        return touched;
    }

    /** An RPN formula over a given row of variables. */
    z3::expr rpn_to_z3_with(const std::vector<int>& rpn, const std::vector<z3::expr>& vars) {
        std::vector<z3::expr> stack;
        stack.reserve(rpn.size());
        for (int token : rpn) {
            if (token >= 0) {
                stack.push_back(vars[token]);
            } else if (token == OP_TRUE) {
                stack.push_back(ctx_.bool_val(true));
            } else if (token == OP_FALSE) {
                stack.push_back(ctx_.bool_val(false));
            } else if (token == OP_NOT) {
                if (stack.empty()) throw std::runtime_error("Z3BMCManager: RPN underflow on OP_NOT");
                z3::expr a = stack.back(); stack.pop_back();
                stack.push_back(!a);
            } else {
                if (stack.size() < 2) throw std::runtime_error("Z3BMCManager: RPN underflow on binary op");
                z3::expr right = stack.back(); stack.pop_back();
                z3::expr left = stack.back(); stack.pop_back();
                if (token == OP_AND) stack.push_back(left && right);
                else if (token == OP_OR) stack.push_back(left || right);
                else if (token == OP_EQUALS) stack.push_back(left == right);
                else throw std::runtime_error("Z3BMCManager: unsupported RPN opcode");
            }
        }
        if (stack.size() != 1) throw std::runtime_error("Z3BMCManager: malformed RPN");
        return stack.back();
    }

    /**
     * Assertions linking `before` to `after` for one action, matching
     * ActionApplier exactly, for each written fact f:
     *   value = before[f], overwritten by the last unconditional write of f,
     *   then by each conditional effect writing f, in order, whose condition
     *   held before the action:  after[f] = ite(cN, vN, ... ite(c1, v1, value)).
     * Non-deterministic facts are left free. Untouched facts keep their value
     * (no assertion when `after` reuses the same variable).
     */
    void append_transition(std::vector<z3::expr>& assertions, const std::vector<z3::expr>& before,
                           const std::vector<z3::expr>& after, const GroundedAction& action,
                           const ProblemDef& problem) {
        std::unordered_set<int> touched;
        std::unordered_map<int, bool> guaranteed_value;
        for (const auto& eff : action.guaranteed_effects) {
            guaranteed_value[eff.first] = eff.second;
            touched.insert(eff.first);
        }
        std::unordered_map<int, std::vector<std::pair<const ConditionalEffect*, bool>>> ces_by_fact;
        for (const auto& ce : action.conditional_effects) {
            std::unordered_map<int, bool> last_in_ce;
            for (const auto& eff : ce.effects) last_in_ce[eff.first] = eff.second;
            for (const auto& [fact_id, value] : last_in_ce) ces_by_fact[fact_id].push_back({&ce, value});
        }
        std::unordered_set<int> written;
        for (const auto& kv : guaranteed_value) written.insert(kv.first);
        for (const auto& kv : ces_by_fact) written.insert(kv.first);
        for (int fact_id : written) {
            touched.insert(fact_id);
            auto git = guaranteed_value.find(fact_id);
            z3::expr value = (git != guaranteed_value.end()) ? ctx_.bool_val(git->second) : before[fact_id];
            auto cit = ces_by_fact.find(fact_id);
            if (cit != ces_by_fact.end()) {
                for (const auto& [ce, v] : cit->second) {
                    value = z3::ite(rpn_to_z3_with(ce->condition_rpn, before), ctx_.bool_val(v), value);
                }
            }
            assertions.push_back(after[fact_id] == value);
        }

        for (int nd_fact : action.non_deterministic_effects) touched.insert(nd_fact);

        for (int f = 0; f < problem.total_predicates; ++f) {
            if (!touched.count(f) && after[f].id() != before[f].id()) {
                assertions.push_back(after[f] == before[f]);
            }
        }
    }
};

} // namespace CPOR
