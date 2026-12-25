// SDR's knowledge translation (KnowledgeTranslation.hpp), solved with FF.
#include <algorithm>
#include <string>
#include "../FFBridge.hpp"
#include "../KnowledgeTranslation.hpp"
#include "test_helpers.hpp"

using namespace CPOR;

namespace {

int position_of(const std::vector<int>& plan, int action) {
    auto it = std::find(plan.begin(), plan.end(), action);
    return it == plan.end() ? -1 : static_cast<int>(it - plan.begin());
}

/**
 * medpks-like: the patient has illness 1 or 2 (oneof). `stain` marks the
 * patient if ill with 1; `inspect` observes the mark. medicate-i cures illness
 * i, and kills the patient otherwise. Goal: cured and not dead.
 * Facts: 0 ill1, 1 ill2, 2 stained, 3 cured, 4 dead.
 * Actions: 0 stain, 1 inspect, 2 medicate1, 3 medicate2.
 */
void load_medpks() {
    ProblemDef& problem = fresh_problem(5);
    problem.oneofs = {{0, 1}};
    problem.goal_rpn = {3, 4, OP_NOT, OP_AND};

    GroundedAction stain;
    stain.id = 0;
    stain.conditional_effects.push_back({{0}, {{2, true}}, {}});
    GroundedAction inspect;
    inspect.id = 1;
    inspect.observe_predicate_id = 2;
    GroundedAction medicate1;
    medicate1.id = 2;
    medicate1.precondition_rpn = {4, OP_NOT};
    medicate1.conditional_effects.push_back({{0}, {{3, true}}, {}});
    medicate1.conditional_effects.push_back({{0, OP_NOT}, {{4, true}}, {}});
    GroundedAction medicate2;
    medicate2.id = 3;
    medicate2.precondition_rpn = {4, OP_NOT};
    medicate2.conditional_effects.push_back({{1}, {{3, true}}, {}});
    medicate2.conditional_effects.push_back({{1, OP_NOT}, {{4, true}}, {}});
    problem.actions = {stain, inspect, medicate1, medicate2};
}

} // namespace

int main() {
    {
        using namespace mini_unix;
        load();
        const ProblemDef& problem = get_global_problem();
        // World 0: the file is in a. Alternative: the file is in b.
        std::vector<PartiallySpecifiedState> worlds{world_with({CUR_ROOT, IN_A}), world_with({CUR_ROOT, IN_B})};
        PartiallySpecifiedState initial;
        auto translated = KnowledgeTranslation::build(problem, worlds, initial);
        check(translated.has_value(), "mini-unix: the translation is built");
        check(translated->actions.size() == problem.actions.size(), "the translation keeps one action per original action");
        // 4 shared facts (one T/F pair each), 2 per-world facts x 2 worlds (T/F each), NR(1).
        check(translated->total_predicates == 4 * 2 + 2 * 2 * 2 + 1, "only the facts the worlds disagree on are copied per world");

        std::vector<int> plan = FFBridge::search_problem(*translated, initial);
        int ls = position_of(plan, LS_A), mv = position_of(plan, MV_A);
        check(!plan.empty() && ls != -1 && mv != -1 && ls < mv, "FF plans ls(a) itself, before mv(a)");

        ProblemDef disjunctive_goal = problem;
        disjunctive_goal.goal_rpn = {IN_ROOT, CUR_ROOT, OP_OR};
        check(!KnowledgeTranslation::build(disjunctive_goal, worlds, initial).has_value(),
              "a goal that is not a conjunction of literals is not translated");
    }
    {
        load_medpks();
        const ProblemDef& problem = get_global_problem();
        // World 0: illness 1. Alternative: illness 2.
        std::vector<PartiallySpecifiedState> worlds{world_with({0}), world_with({1})};
        PartiallySpecifiedState initial;
        auto translated = KnowledgeTranslation::build(problem, worlds, initial);
        check(translated.has_value(), "medpks: the translation is built");
        std::vector<int> plan = FFBridge::search_problem(*translated, initial);
        int inspect = position_of(plan, 1), medicate = position_of(plan, 2);
        check(!plan.empty() && inspect != -1 && medicate != -1 && inspect < medicate,
              "medpks: the plan inspects before the irreversible medicate (protected goal literal)");
    }

    std::cout << "All translation tests passed." << std::endl;
    return 0;
}
