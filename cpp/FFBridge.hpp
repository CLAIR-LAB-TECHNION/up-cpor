#pragma once
#include <cstdint>
#include <vector>
#include "ProblemData.hpp"
#include "State.hpp"

namespace CPOR {

/**
 * @class FFBridge
 * @brief Loads a ProblemDef into the FF planner (FF-v2.3) and runs FF's search.
 *
 * FF handles STRIPS: preconditions, effect conditions and goals that are
 * conjunctions of positive facts. The translation:
 *  - a negative literal "not P" becomes a shadow fact not-P, kept consistent
 *    by every effect that writes P;
 *  - a formula that is not a conjunction of literals (a genuine OR or
 *    EQUALS) is relaxed: inside a conjunction such a conjunct is dropped,
 *    a precondition that is entirely unrepresentable becomes "always
 *    applicable", and an unrepresentable effect condition is treated as
 *    never firing;
 *  - a non-deterministic effect is relaxed to "may add the fact";
 *  - a sensing action has no effect for FF.
 * The relaxations make FF more optimistic, never wrong about what the engine
 * commits to: every action FF proposes is checked against the real belief
 * before it is used.
 *
 * FF keeps one problem in global C state. build() loads the main problem;
 * search_problem() temporarily loads another one (the SDR translation), and
 * the main problem is reloaded automatically on the next search().
 */
class FFBridge {
public:
    /** Loads `problem` as the main problem. Call once per problem load. Returns is_available(). */
    static bool build(const ProblemDef& problem);

    /** Whether the main problem could be loaded (false for an unrepresentable or always-false goal). */
    static bool is_available();

    /** FF's plan from a fully known state of the main problem, as action ids; empty if none. */
    static std::vector<int> search(const PartiallySpecifiedState& concrete_state);

    /** FF's plan for another problem (e.g. the SDR translation) from `initial`; empty if none. */
    static std::vector<int> search_problem(const ProblemDef& problem, const PartiallySpecifiedState& initial);

private:
    static bool load_into_ff(const ProblemDef& problem);
    static bool ensure_original_loaded();
    /** FF's initial-state bitset: the true facts plus the shadow not-P of every false negated fact. */
    static std::vector<uint64_t> build_extended_bitset(const PartiallySpecifiedState& concrete_state);

    static bool s_available;            ///< the main problem is representable in FF
    static bool s_original_loaded;      ///< FF currently holds the main problem
    static const ProblemDef* s_original;
    static int s_total_predicates;      ///< facts of the problem FF currently holds
    /** Per fact of the loaded problem: id of its shadow not-P fact, or -1 if it is never negated. */
    static std::vector<int> s_shadow_fact_of;
    static int s_num_ff_facts;          ///< facts plus shadow facts
};

} // namespace CPOR
