// PartiallySpecifiedState: three-valued facts, equality and hashing, broken
// constraints, and conditional provenance.
#include "test_helpers.hpp"

int main() {
    fresh_problem(100);

    PartiallySpecifiedState state(100);
    check(state.is_unknown(5) && state.is_unknown(99), "every fact starts unknown");

    state.set_known_value(5, true);
    check(state.is_true(5) && !state.is_unknown(5), "set_known_value(true)");
    state.set_known_value(12, false);
    check(state.is_false(12) && !state.is_true(12), "set_known_value(false)");
    state.set_known_value(70, true);
    check(state.is_true(70), "a fact in the second 64-bit word");
    state.set_unknown(5);
    check(state.is_unknown(5), "set_unknown");

    PartiallySpecifiedState a(100), b(100);
    a.set_known_value(3, true);
    b.set_known_value(3, true);
    check(a == b && StateHasher{}(a) == StateHasher{}(b), "equal beliefs are equal and hash equally");
    b.mark_constraint_broken(2);
    check(!(a == b), "beliefs differing only in broken constraints differ");
    check(b.is_constraint_broken(2) && !b.is_constraint_broken(3), "broken-constraint bits");
    a.mark_constraint_broken(2);
    check(a == b && StateHasher{}(a) == StateHasher{}(b), "same broken constraints: equal again");

    // Provenance: fact 8 became unknown because condition (7 AND NOT 6) was unknown.
    PartiallySpecifiedState p(100);
    p.record_conditional_provenance(8, {{7, true}, {6, false}}, true);
    p.set_known_value(8, true);
    p.apply_provenance_deductions();
    check(p.is_true(7) && p.is_false(6), "observing the effect's value proves every pending literal");

    PartiallySpecifiedState q(100);
    q.record_conditional_provenance(8, {{7, true}}, true);
    q.set_known_value(8, false);
    q.apply_provenance_deductions();
    check(q.is_false(7), "observing the other value with one pending literal proves it false");

    PartiallySpecifiedState r(100);
    r.record_conditional_provenance(8, {{7, true}, {6, true}}, true);
    r.set_known_value(8, false);
    r.apply_provenance_deductions();
    check(r.is_unknown(7) && r.is_unknown(6), "with two pending literals the other value proves nothing");

    PartiallySpecifiedState s(100);
    s.record_conditional_provenance(8, {{7, true}}, true);
    s.drop_provenance_mentioning(7);
    s.set_known_value(8, true);
    s.apply_provenance_deductions();
    check(s.is_unknown(7), "provenance about a fact that changed is dropped");

    std::cout << "All State tests passed." << std::endl;
    return 0;
}
