#pragma once
#include <optional>
#include <utility>
#include <vector>
#include "Evaluator.hpp"
#include "ProblemData.hpp"
#include "State.hpp"

/**
 * @file KnowledgeTranslation.hpp
 * @brief SDR's knowledge ("tagged") translation (Brafman & Shani, JAIR 2012).
 *
 * Input: a few fully known worlds consistent with the current belief. World 0
 * is the one the planner assumes is real; worlds 1..W-1 are alternatives
 * ("tags"). Output: a classical problem whose plans must work in every world
 * not yet ruled out. A sensing action rules out each world that disagrees
 * with world 0 on the observed fact, so the classical planner chooses sensing
 * actions itself whenever a precondition or the goal is not yet known.
 *
 * Encoding (positive literals and conditional effects only):
 *   T(w,f)  f is true in world w        F(w,f)  f is false in world w
 *   NR(w)   world w (w >= 1) has not been ruled out
 *   OK(w)   world w (w >= 1) has not been irreversibly harmed (see below)
 *
 * - Preconditions and the goal must hold in every world. A ruled-out world
 *   gets both T(w,f) and F(w,f) for every fact a formula can mention, so it
 *   satisfies every literal; its later effects are disabled by NR(w).
 * - Only facts on which the worlds can differ get per-world copies. A fact the
 *   worlds agree on, and that no world-dependent effect can write, evolves
 *   identically everywhere and gets one shared T/F pair.
 * - Protected literals: a goal literal no action can make true again (e.g.
 *   "not dead"). Violating one in a live alternative world deletes OK(w), and
 *   the goal requires OK(w). Ruling a world out does not restore OK(w), so the
 *   planner must sense before an action that would harm an alternative world
 *   irreversibly.
 * - Formulas that are not plain conjunctions of literals are relaxed: such a
 *   precondition is dropped and such a conditional effect is ignored. Every
 *   step of a resulting plan is checked against the real belief before use.
 *
 * Translated action i is original action i, so a translated plan is a plan of
 * original action ids.
 */
namespace CPOR {

class KnowledgeTranslation {
public:
    /**
     * Builds the translated problem and its initial state (`out_initial`).
     * Returns std::nullopt if `worlds` is empty or the goal is not a plain
     * conjunction of literals.
     */
    static std::optional<ProblemDef> build(const ProblemDef& problem,
                                           const std::vector<PartiallySpecifiedState>& worlds,
                                           PartiallySpecifiedState& out_initial) {
        const int N = problem.total_predicates;
        const int W = static_cast<int>(worlds.size());
        if (W == 0) return std::nullopt;

        auto goal = flat_conjunction(problem.goal_rpn);
        if (!goal.first) return std::nullopt;

        // Per-world facts: those on which the worlds differ, plus anything a
        // conditional effect with a per-world condition writes (to a fixpoint).
        std::vector<char> per_world(N, 0);
        for (int f = 0; f < N; ++f) {
            for (int w = 1; w < W; ++w) {
                if (worlds[w].is_true(f) != worlds[0].is_true(f)) { per_world[f] = 1; break; }
            }
        }
        bool grew = true;
        while (grew) {
            grew = false;
            for (const auto& a : problem.actions) {
                for (const auto& ce : a.conditional_effects) {
                    bool depends_on_world = false;
                    for (int t : ce.condition_rpn) if (t >= 0 && per_world[t]) { depends_on_world = true; break; }
                    if (!depends_on_world) continue;
                    for (const auto& e : ce.effects) {
                        if (!per_world[e.first]) { per_world[e.first] = 1; grew = true; }
                    }
                }
            }
        }

        // Fact ids: shared T/F pairs, then per-world T/F pairs, then NR(w), then OK(w).
        std::vector<int> shared_id(N, -1), pw_index(N, -1);
        int next = 0;
        for (int f = 0; f < N; ++f) {
            if (!per_world[f]) { shared_id[f] = next; next += 2; }
        }
        std::vector<int> pw_facts;
        for (int f = 0; f < N; ++f) if (per_world[f]) { pw_index[f] = static_cast<int>(pw_facts.size()); pw_facts.push_back(f); }
        const int P = static_cast<int>(pw_facts.size());
        const int base_pw = next;
        next += 2 * W * P;
        const int base_nr = next;
        next += (W - 1);

        // violating_value[f]: the value of f that violates a protected goal literal, or -1.
        std::vector<int> violating_value(N, -1);
        for (const auto& lit : goal.second) {
            bool restorable = false;
            for (const auto& a : problem.actions) {
                for (const auto& e : a.guaranteed_effects) if (e.first == lit.first && e.second == lit.second) restorable = true;
                for (const auto& ce : a.conditional_effects)
                    for (const auto& e : ce.effects) if (e.first == lit.first && e.second == lit.second) restorable = true;
            }
            if (!restorable) violating_value[lit.first] = lit.second ? 0 : 1;
        }
        bool any_protected = false;
        for (int f = 0; f < N; ++f) if (violating_value[f] != -1 && per_world[f]) any_protected = true;
        const int base_ok = next;
        if (any_protected) next += (W - 1);
        const int total = next;

        auto Tf = [&](int w, int f) {
            return per_world[f] ? base_pw + 2 * (w * P + pw_index[f]) : shared_id[f];
        };
        auto Ff = [&](int w, int f) {
            return per_world[f] ? base_pw + 2 * (w * P + pw_index[f]) + 1 : shared_id[f] + 1;
        };
        auto NR = [base_nr](int w) { return base_nr + (w - 1); };
        auto OK = [base_ok](int w) { return base_ok + (w - 1); };

        // Facts a ruled-out world must satisfy: those some formula can mention.
        std::vector<char> mentioned(N, 0);
        auto mark = [&mentioned](const std::vector<int>& rpn) {
            for (int t : rpn) if (t >= 0) mentioned[t] = 1;
        };
        mark(problem.goal_rpn);
        for (const auto& a : problem.actions) {
            mark(a.precondition_rpn);
            for (const auto& ce : a.conditional_effects) mark(ce.condition_rpn);
        }
        std::vector<int> refute_facts;
        for (int f : pw_facts) if (mentioned[f]) refute_facts.push_back(f);

        ProblemDef out;
        out.total_predicates = total;
        out.comparable_mask.assign((total / 64) + 1, ~0ULL);

        auto lit_fact = [&](int w, const std::pair<int, bool>& lit) {
            return lit.second ? Tf(w, lit.first) : Ff(w, lit.first);
        };
        auto and_chain = [](std::vector<int>& rpn, int fact) {
            bool first = rpn.empty();
            rpn.push_back(fact);
            if (!first) rpn.push_back(OP_AND);
        };
        // f := v in world w.
        auto write = [&](std::vector<std::pair<int, bool>>& effs, int w, int f, bool v) {
            effs.push_back({v ? Tf(w, f) : Ff(w, f), true});
            effs.push_back({v ? Ff(w, f) : Tf(w, f), false});
        };
        // ...and, if that violates a protected literal in an alternative world, delete OK(w).
        auto write_guarded = [&](std::vector<std::pair<int, bool>>& effs, int w, int f, bool v) {
            write(effs, w, f, v);
            if (any_protected && w >= 1 && per_world[f] && violating_value[f] == (v ? 1 : 0)) {
                effs.push_back({OK(w), false});
            }
        };
        // Literals required in every world: shared literals once, per-world ones per world.
        auto require = [&](std::vector<int>& rpn, const std::vector<std::pair<int, bool>>& lits) {
            for (const auto& lit : lits) {
                if (!per_world[lit.first]) { and_chain(rpn, lit_fact(0, lit)); continue; }
                for (int w = 0; w < W; ++w) and_chain(rpn, lit_fact(w, lit));
            }
        };

        require(out.goal_rpn, goal.second);
        if (any_protected) {
            for (int w = 1; w < W; ++w) and_chain(out.goal_rpn, OK(w));
        }

        out.actions.reserve(problem.actions.size());
        for (const auto& a : problem.actions) {
            GroundedAction t;
            t.id = a.id;
            t.observe_predicate_id = -1;  // sensing is expressed by its effects below

            auto pre = flat_conjunction(a.precondition_rpn);
            if (!pre.first) pre = {true, {}};
            require(t.precondition_rpn, pre.second);

            // Unconditional effects: shared facts once; per-world facts in
            // world 0 always and in each other world while it is live.
            std::vector<std::pair<int, bool>> pw_guaranteed;
            for (const auto& e : a.guaranteed_effects) {
                write(t.guaranteed_effects, 0, e.first, e.second);
                if (per_world[e.first]) pw_guaranteed.push_back(e);
            }
            for (int w = 1; w < W && !pw_guaranteed.empty(); ++w) {
                ConditionalEffect ce;
                and_chain(ce.condition_rpn, NR(w));
                for (const auto& e : pw_guaranteed) write_guarded(ce.effects, w, e.first, e.second);
                t.conditional_effects.push_back(std::move(ce));
            }

            // Conditional effects: one shared copy when nothing about them is
            // world-specific, otherwise one copy per live world.
            for (const auto& oce : a.conditional_effects) {
                auto cond = flat_conjunction(oce.condition_rpn);
                if (!cond.first) continue;
                bool cond_per_world = false;
                for (const auto& lit : cond.second) if (per_world[lit.first]) { cond_per_world = true; break; }
                bool writes_per_world = false;
                for (const auto& e : oce.effects) if (per_world[e.first]) { writes_per_world = true; break; }
                if (!cond_per_world && !writes_per_world) {
                    ConditionalEffect ce;
                    for (const auto& lit : cond.second) and_chain(ce.condition_rpn, lit_fact(0, lit));
                    for (const auto& e : oce.effects) write(ce.effects, 0, e.first, e.second);
                    t.conditional_effects.push_back(std::move(ce));
                    continue;
                }
                for (int w = 0; w < W; ++w) {
                    ConditionalEffect ce;
                    if (w >= 1) and_chain(ce.condition_rpn, NR(w));
                    for (const auto& lit : cond.second) and_chain(ce.condition_rpn, lit_fact(w, lit));
                    for (const auto& e : oce.effects) {
                        // A shared target is written once, by world 0's copy.
                        if (!per_world[e.first] && w >= 1) continue;
                        write_guarded(ce.effects, w, e.first, e.second);
                    }
                    if (!ce.effects.empty()) t.conditional_effects.push_back(std::move(ce));
                }
            }

            // Sensing rules out every live world whose value of the observed
            // fact differs from world 0's. Only when the fact can differ
            // between worlds, and only when the action itself can't change it
            // (the conditions read the state before the action, the
            // observation reads it after).
            if (a.observe_predicate_id != -1 && per_world[a.observe_predicate_id] &&
                !a.may_write(a.observe_predicate_id)) {
                const int o = a.observe_predicate_id;
                for (int w = 1; w < W; ++w) {
                    for (int world0_value = 0; world0_value < 2; ++world0_value) {
                        ConditionalEffect ce;
                        and_chain(ce.condition_rpn, NR(w));
                        and_chain(ce.condition_rpn, world0_value ? Tf(0, o) : Ff(0, o));
                        and_chain(ce.condition_rpn, world0_value ? Ff(w, o) : Tf(w, o));
                        ce.effects.push_back({NR(w), false});
                        for (int f : refute_facts) {
                            ce.effects.push_back({Tf(w, f), true});
                            ce.effects.push_back({Ff(w, f), true});
                        }
                        t.conditional_effects.push_back(std::move(ce));
                    }
                }
            }
            out.actions.push_back(std::move(t));
        }

        // Initial state: shared facts from world 0, per-world facts from each
        // world, every alternative live, and OK(w) unless world w already
        // violates a protected literal.
        out_initial = PartiallySpecifiedState(total);
        for (int f = 0; f < total; ++f) out_initial.set_known_value(f, false);
        for (int f = 0; f < N; ++f) {
            if (per_world[f]) {
                for (int w = 0; w < W; ++w) {
                    bool v = worlds[w].is_true(f);
                    out_initial.set_known_value(v ? Tf(w, f) : Ff(w, f), true);
                }
            } else {
                bool v = worlds[0].is_true(f);
                out_initial.set_known_value(v ? Tf(0, f) : Ff(0, f), true);
            }
        }
        for (int w = 1; w < W; ++w) out_initial.set_known_value(NR(w), true);
        if (any_protected) {
            for (int w = 1; w < W; ++w) {
                bool ok = true;
                for (int f = 0; f < N; ++f) {
                    if (violating_value[f] != -1 && per_world[f] && worlds[w].is_true(f) == (violating_value[f] == 1)) ok = false;
                }
                out_initial.set_known_value(OK(w), ok);
            }
        }
        return out;
    }
};

} // namespace CPOR
