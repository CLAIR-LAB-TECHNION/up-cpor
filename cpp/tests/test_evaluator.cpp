// Evaluator: three-valued RPN evaluation, evaluation modes, and flat_conjunction.
#include <stdexcept>
#include "test_helpers.hpp"

int main() {
    fresh_problem(10);
    PartiallySpecifiedState state(10);
    state.set_known_value(0, true);   // fact 0 TRUE
    state.set_known_value(1, false);  // fact 1 FALSE
                                      // fact 2 UNKNOWN

    check(Evaluator::evaluate_rpn_raw({0, 2, OP_AND}, state) == VAL_UNKNOWN, "TRUE and UNKNOWN = UNKNOWN");
    check(Evaluator::evaluate_rpn_raw({1, 2, OP_AND}, state) == VAL_FALSE, "FALSE and UNKNOWN = FALSE");
    check(Evaluator::evaluate_rpn_raw({0, 2, OP_OR}, state) == VAL_TRUE, "TRUE or UNKNOWN = TRUE");
    check(Evaluator::evaluate_rpn_raw({1, 2, OP_OR}, state) == VAL_UNKNOWN, "FALSE or UNKNOWN = UNKNOWN");
    check(Evaluator::evaluate_rpn_raw({2, OP_NOT}, state) == VAL_UNKNOWN, "not UNKNOWN = UNKNOWN");
    check(Evaluator::evaluate_rpn_raw({1, OP_NOT}, state) == VAL_TRUE, "not FALSE = TRUE");
    check(Evaluator::evaluate_rpn_raw({0, 1, OP_EQUALS}, state) == VAL_FALSE, "TRUE = FALSE is FALSE");
    check(Evaluator::evaluate_rpn_raw({0, 2, OP_EQUALS}, state) == VAL_UNKNOWN, "anything = UNKNOWN is UNKNOWN");
    check(Evaluator::evaluate_rpn_raw({}, state) == VAL_TRUE, "the empty formula is TRUE");
    check(Evaluator::evaluate_rpn_raw({0, 0, OP_AND, 2, OP_AND}, state) == VAL_UNKNOWN, "a left-folded chain");

    check(!Evaluator::evaluate({2}, state, EvalMode::PESSIMISTIC), "PESSIMISTIC: UNKNOWN counts as false");
    check(Evaluator::evaluate({2}, state, EvalMode::OPTIMISTIC), "OPTIMISTIC: UNKNOWN counts as true");

    bool threw = false;
    try { Evaluator::evaluate_rpn_raw({0, OP_AND}, state); } catch (const std::runtime_error&) { threw = true; }
    check(threw, "a malformed formula throws");

    auto lits = flat_conjunction({4, 1, OP_NOT, OP_AND});
    check(lits.first && lits.second.size() == 2 && lits.second[0] == std::make_pair(4, true) &&
          lits.second[1] == std::make_pair(1, false), "flat_conjunction reads a conjunction of literals");
    check(!flat_conjunction({4, 1, OP_OR}).first, "flat_conjunction rejects OR");
    check(!flat_conjunction({4, 1, OP_AND, OP_NOT}).first, "flat_conjunction rejects a negated conjunction");
    check(flat_conjunction({}).first && flat_conjunction({}).second.empty(), "flat_conjunction: empty formula");

    std::cout << "All Evaluator tests passed." << std::endl;
    return 0;
}
