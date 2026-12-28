// SPDX-License-Identifier: GPL-3.0-or-later
#include "cpor/closed_nodes.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "oracles/explicit_belief.hpp"
#include "util/run.hpp"

using namespace cpor;
using Sets = std::vector<std::vector<Literal>>;

namespace {

const Formula always(true);
constexpr int kGoal = PlanGraph::kGoal;

/// A problem and a finished plan for it, written down node by node.
struct Fixture {
  explicit Fixture(std::vector<std::string> facts) : problem(std::make_shared<Problem>(std::move(facts))) {}

  /// Adds the actions: sensing ones for facts, others with a precondition and effects, unconditional ones or any.
  int sense(Literal fact, Formula precondition = always) {
    problem->add_sensing_action("sense", precondition, fact.fact());
    return static_cast<int>(problem->actions.size()) - 1;
  }
  int act(Formula precondition, const std::vector<Literal>& effects) {
    std::vector<Effect> unconditional;
    for (Literal l : effects) unconditional.push_back({always, l});
    return act_if(precondition, unconditional);
  }
  int act_if(Formula precondition, const std::vector<Effect>& effects) {
    problem->add_action("act", precondition, effects);
    return static_cast<int>(problem->actions.size()) - 1;
  }

  Situation situation() const {
    return {std::make_shared<ExplicitBelief>(problem, 1000, std::make_shared<Run>()), {}, {}};
  }

  /// Adds a node that is attached to `parent` and was planned in `at`. What is known there is recorded as `known` if
  /// that is given.
  int node(ClosedNodes& closed, int parent, int action, const Situation& at,
           const std::optional<LiteralSet>& known = std::nullopt) {
    graph.nodes.push_back({action});
    planned_in.push_back(at);
    closed.add(parent, known ? *known : at.belief->known());
    return static_cast<int>(graph.nodes.size()) - 1;
  }

  /// The goal follows `node`, where a sensing action shows `value`.
  void reach_goal(ClosedNodes& closed, int node, int value = 0) {
    const int action = graph.nodes[node].action;
    const std::optional<int> observed = problem->actions[action].observed;
    const Situation goal =
        observed ? planned_in[node].after(Literal(*observed, value == 1)) : planned_in[node].after(*problem, action);
    graph.nodes[node].next[value] = kGoal;
    closed.goal_reached(graph, node, value, goal.belief->known());
  }

  std::shared_ptr<Problem> problem;
  PlanGraph graph;
  std::vector<Situation> planned_in;  // by node
  int polls = 0;
  Deadline deadline{[this] { ++polls; }, std::chrono::milliseconds(0)};
};

/// A belief that answers no question.
struct Unasked : ExplicitBelief {
  using ExplicitBelief::ExplicitBelief;
  bool entails(Formula, const std::vector<Literal>&) const override { throw std::logic_error("a question"); }
};

}  // namespace

TEST_CASE("an action needs its precondition and what the rest needs except its effects") {
  const Literal p(0, true), q(1, true), r(2, true), s(3, true);
  Fixture f({"p", "q", "r", "s"});
  for (Literal l : {p, ~q, r, s}) f.problem->initial.known.insert(l);
  const int a = f.act(p, {q, ~p}), wait = f.act(s, {});
  f.problem->goal = f.problem->formulas.conjunction({q, ~p, r});
  ClosedNodes closed(*f.problem, f.deadline);
  const int n = f.node(closed, -1, a, f.situation());
  CHECK_FALSE(closed.requirements(n));
  CHECK_FALSE(closed.find(f.situation()));
  f.reach_goal(closed, n);
  REQUIRE(closed.requirements(n));
  CHECK(closed.requirements(n)->known.literals() == std::vector<Literal>{p, r});
  CHECK(closed.requirements(n)->hidden.empty());
  CHECK(closed.requirements(n)->observations->empty());
  CHECK(closed.find(f.situation()) == n);
  // What is recorded as known is enough if there are no observations.
  CHECK(closed.find({std::make_shared<Unasked>(f.problem, 1000, std::make_shared<Run>()), {}, {}}) == n);
  const Situation after = f.situation().after(*f.problem, a);
  CHECK_FALSE(closed.find(after));  // p is not known there

  const int without_effects = f.node(closed, -1, wait, after);
  f.reach_goal(closed, without_effects);
  CHECK(closed.requirements(without_effects)->known.literals() == std::vector<Literal>{~p, q, r, s});
}

TEST_CASE("the doors of CPOR Example 5.2") {
  // One of d, e, f is unlocked. The plan climbs up to them, tries d, then e, and then goes through f without trying it.
  const Literal d(0, true), e(1, true), f(2, true), below(3, true), at(4, true), up(5, true);
  Fixture x({"d", "e", "f", "below", "at", "up"});
  for (Literal l : {below, ~at, ~up}) x.problem->initial.known.insert(l);
  x.problem->initial.oneofs = {{d, e, f}};
  x.problem->initial.constraints = {x.problem->formulas.disjunction({~d, ~e})};  // which the oneof implies
  x.problem->goal = up;
  const int climb = x.act(below, {at, ~below});
  const int try_d = x.sense(d, at), try_e = x.sense(e, at);
  const auto through = [&](Literal door) { return x.act(x.problem->formulas.conjunction({at, door}), {up, ~at}); };
  const int go_d = through(d), go_e = through(e), go_f = through(f);

  ClosedNodes closed(*x.problem, x.deadline);
  CHECK(x.polls == 6 + 1 + 1 + 3);  // there are six actions, one constraint, one oneof and three hidden facts
  const Situation start = x.situation(), s0 = start.after(*x.problem, climb), locked = s0.after(~d);
  const int root = x.node(closed, -1, climb, start);
  const int first = x.node(closed, root, try_d, s0);
  const int second = x.node(closed, first, try_e, locked);
  const int last = x.node(closed, second, go_f, locked.after(~e));
  const int via_e = x.node(closed, second, go_e, locked.after(e));
  const int via_d = x.node(closed, first, go_d, s0.after(d));
  x.graph.nodes[root].next[0] = first;
  x.graph.nodes[first].next = {second, via_d};
  x.graph.nodes[second].next = {last, via_e};
  const auto finish = [&](int node) { x.reach_goal(closed, node); };
  finish(last);
  finish(via_e);

  const auto& needs = *closed.requirements(second);
  CHECK(needs.known.literals() == std::vector<Literal>{at});
  CHECK(needs.hidden == std::vector<int>{1, 2});
  CHECK(needs.observations->size() == 1);
  CHECK(needs.observations->at(f) == Sets{{~e}});
  CHECK(closed.find(locked) == second);
  CHECK_FALSE(closed.find(s0));  // d may be unlocked, so that e is locked does not prove f
  CHECK_FALSE(closed.find(start.after(~d)));

  x.polls = 0;
  finish(via_d);
  CHECK(x.polls == 3 + 4 + 1);  // it closes three nodes; there are four effects and one set of observations
  CHECK(closed.requirements(first)->known.literals() == std::vector<Literal>{at});
  CHECK(closed.requirements(root)->known.literals() == std::vector<Literal>{below});
  for (int node : {first, root}) {
    CHECK(closed.requirements(node)->hidden == std::vector<int>{0, 1, 2});
    CHECK(closed.requirements(node)->observations->at(f) == Sets{{~d, ~e}});
  }
  x.polls = 0;
  CHECK(closed.find(start) == root);
  CHECK(x.polls == 1);
  CHECK(closed.find(s0) == first);
  CHECK(closed.find(s0.after(d)) == via_d);
}

TEST_CASE("a plan is reused only where its observations prove the same") {
  // The plan for "c" senses q, then r or s, and then needs p. It was made where c holds; where c is false,
  // q and r do not prove p.
  const Literal c(0, true), q(1, true), r(2, true), s(3, true), p(4, true), done(5, true);
  Fixture x({"c", "q", "r", "s", "p", "done"});
  FormulaPool& pool = x.problem->formulas;
  x.problem->initial.known.insert(~done);
  x.problem->initial.constraints = {pool.disjunction({~c, ~q, ~r, p}), pool.disjunction({q, ~s, p})};
  x.problem->goal = done;
  const int sense_q = x.sense(q), sense_r = x.sense(r), sense_s = x.sense(s);
  const int finish = x.act(p, {done}), without_r = x.act(~r, {done}), without_s = x.act(~s, {done});

  ClosedNodes closed(*x.problem, x.deadline);
  const Situation with_c = x.situation().after(c);
  const int root = x.node(closed, -1, sense_q, with_c);
  std::vector<int> leaves;
  for (Literal seen : {~q, q}) {
    const Literal then = seen == q ? r : s;
    const Situation at = with_c.after(seen);
    const int branch = x.node(closed, root, seen == q ? sense_r : sense_s, at);
    x.graph.nodes[root].next[seen == q] = branch;
    for (Literal second : {~then, then}) {
      const int leaf = x.node(closed, branch,
                              second == then ? finish
                              : then == r    ? without_r
                                             : without_s,
                              at.after(second));
      x.graph.nodes[branch].next[second == then] = leaf;
      leaves.push_back(leaf);
    }
  }
  for (int leaf : leaves) x.reach_goal(closed, leaf);

  CHECK(closed.requirements(root)->observations->at(p) == Sets{{q, r}, {~q, s}});
  CHECK(closed.find(with_c) == root);
  CHECK_FALSE(closed.find(x.situation().after(~c)));
  CHECK_FALSE(closed.find(x.situation()));
}

TEST_CASE("both outcomes of a sensing action count if they lead to the same node") {
  // The plan senses q, whatever that shows goes on with sensing r, and then needs p. It was made where c holds; where
  // c is false, r proves p only together with q. So r alone has to prove p.
  const Literal c(0, true), q(1, true), r(2, true), p(3, true), done(4, true), m(5, true), n(6, true);
  Fixture x({"c", "q", "r", "p", "done", "m", "n"});
  FormulaPool& pool = x.problem->formulas;
  for (Literal l : {~done, m, n}) x.problem->initial.known.insert(l);
  // The last one connects m to q.
  x.problem->initial.constraints = {pool.disjunction({~c, ~r, p}), pool.disjunction({~q, ~r, p}),
                                    pool.disjunction({m, q})};
  x.problem->goal = done;
  const int sense_q = x.sense(q), sense_r = x.sense(r), finish = x.act(p, {done}), without_r = x.act(~r, {done});
  ClosedNodes closed(*x.problem, x.deadline);
  const Situation with_c = x.situation().after(c), with_q = with_c.after(q);
  const int root = x.node(closed, -1, sense_q, with_c);
  const int shared = x.node(closed, root, sense_r, with_q);
  const int if_r = x.node(closed, shared, finish, with_q.after(r));
  const int if_not_r = x.node(closed, shared, without_r, with_q.after(~r));
  x.graph.nodes[root].next = {shared, shared};
  x.graph.nodes[shared].next = {if_not_r, if_r};
  for (int leaf : {if_r, if_not_r}) {
    x.reach_goal(closed, leaf);
  }
  CHECK(closed.requirements(root)->observations->at(p) == Sets{{r}});
  CHECK(closed.find(with_c) == shared);
  CHECK_FALSE(closed.find(x.situation().after(~c)));

  // The same if there is another action before that node after each outcome.
  const int other_root = x.node(closed, -1, sense_q, with_c);
  for (Literal seen : {~q, q}) {
    const int before = x.node(closed, other_root, x.act(seen == q ? m : n, {}), with_c.after(seen));
    x.graph.nodes[before].next[0] = shared;
    x.graph.nodes[other_root].next[seen == q] = before;
    closed.successor_closed(x.graph, before);
  }
  REQUIRE(closed.requirements(other_root));
  CHECK(closed.requirements(other_root)->known.literals() == std::vector<Literal>{m, n});
  CHECK(closed.requirements(other_root)->observations->at(p) == Sets{{r}});

  x.reach_goal(closed, x.node(closed, -1, x.act(always, {done}), with_c));  // a shorter plan
  CHECK(closed.find(with_c) == shared);                                     // still the first one that serves
}

TEST_CASE("one outcome proves a literal at once and the other one only with a second observation") {
  // The plan senses q. After one outcome it needs p, and after the other it senses r and needs p if r is true. It was
  // made where c and d hold, on which the two proofs depend. It needs s as well, which the same observations always
  // prove.
  const Literal c(0, true), d(1, true), q(2, true), r(3, true), p(4, true), done(5, true), s(6, true);
  for (Literal direct : {q, ~q}) {
    Fixture x({"c", "d", "q", "r", "p", "done", "s"});
    FormulaPool& pool = x.problem->formulas;
    x.problem->initial.known.insert(~done);
    x.problem->initial.constraints = {pool.disjunction({~c, ~direct, p}), pool.disjunction({~d, direct, ~r, p}),
                                      pool.disjunction({~direct, s}), pool.disjunction({direct, ~r, s})};
    x.problem->goal = done;
    const int sense_q = x.sense(q), sense_r = x.sense(r);
    const int finish = x.act(pool.conjunction({p, s}), {done}), without_r = x.act(~r, {done});
    ClosedNodes closed(*x.problem, x.deadline);
    const Situation made = x.situation().after(c).after(d), other = made.after(~direct);
    const int root = x.node(closed, -1, sense_q, made);
    const int at_once = x.node(closed, root, finish, made.after(direct)), look = x.node(closed, root, sense_r, other);
    const int if_not_r = x.node(closed, look, without_r, other.after(~r));
    const int if_r = x.node(closed, look, finish, other.after(r));
    x.graph.nodes[root].next[direct.value()] = at_once;
    x.graph.nodes[root].next[!direct.value()] = look;
    x.graph.nodes[look].next = {if_not_r, if_r};
    for (int n : {at_once, if_not_r, if_r}) x.reach_goal(closed, n);
    Sets sets{{direct}, {~direct, r}};
    std::sort(sets.begin(), sets.end());
    for (Literal needed : {p, s}) CHECK(closed.requirements(root)->observations->at(needed) == sets);
    CHECK(closed.find(made));
    CHECK_FALSE(closed.find(x.situation().after(c).after(~d)));
    CHECK_FALSE(closed.find(x.situation().after(~c).after(d)));
  }
}

TEST_CASE("only the smallest observation sets are kept, and observations about other things stay out") {
  // a implies p. A clause also has c in it, which proves nothing; b is in the same constraint, but in no clause with
  // the others.
  const Literal a(0, true), b(1, true), c(2, true), p(3, true), d(4, true);
  // The plan senses b. After `direct` it senses a, and otherwise first c, and a only if c is false.
  for (Literal direct : {b, ~b}) {
    Fixture x({"a", "b", "c", "p", "d"});
    FormulaPool& pool = x.problem->formulas;
    x.problem->initial.constraints = {
        pool.conjunction({pool.disjunction({~a, p}), pool.disjunction({~a, c, p}), pool.disjunction({b, d})})};
    x.problem->goal = p;
    const int sense_a = x.sense(a), sense_b = x.sense(b), sense_c = x.sense(c), make = x.act(always, {p});
    ClosedNodes closed(*x.problem, x.deadline);
    std::vector<int> last;
    const auto by_a = [&](int parent, const Situation& at) {
      const int look = x.node(closed, parent, sense_a, at);
      last.push_back(x.node(closed, look, make, at.after(~a)));
      x.graph.nodes[look].next[0] = last.back();
      x.reach_goal(closed, look, 1);
      return look;
    };
    const Situation s0 = x.situation(), other = s0.after(~direct);
    const int root = x.node(closed, -1, sense_b, s0);
    x.graph.nodes[root].next[direct.value()] = by_a(root, s0.after(direct));
    const int by_c = x.node(closed, root, sense_c, other);
    x.graph.nodes[root].next[!direct.value()] = by_c;
    const int without_c = by_a(by_c, other.after(~c));
    last.push_back(x.node(closed, by_c, make, other.after(c)));
    x.graph.nodes[by_c].next = {without_c, last.back()};
    for (int n : last) {
      x.reach_goal(closed, n);
    }
    CHECK(closed.requirements(by_c)->observations->at(p) == Sets{{a, ~c}});
    const auto& needs = *closed.requirements(root);
    CHECK(needs.known.literals().empty());
    CHECK(needs.hidden == std::vector<int>{0, 1, 2, 3});
    CHECK(needs.observations->at(p) == Sets{{a}});
    CHECK(closed.find(s0.after(b)) == last.front());  // its plan needs nothing
  }
}

TEST_CASE("an observation counts for a fact that it is connected to by effects") {
  // Two actions turned the light y on, by a or by b or c. The plan senses y, and if it is on a, then b, and if both are
  // false it needs c.
  const Literal a(0, true), b(1, true), c(2, true), y(3, true), done(4, true);
  Fixture x({"a", "b", "c", "y", "done"});
  for (Literal l : {~y, ~done}) x.problem->initial.known.insert(l);
  x.problem->goal = done;
  const int by_first = x.act_if(always, {{a, y}}), by_second = x.act_if(always, {{b, y}, {c, y}});
  const int sense_a = x.sense(a), sense_b = x.sense(b), finish = x.act(c, {done}), other = x.act(always, {done});
  const int sense_y = x.sense(y);
  ClosedNodes closed(*x.problem, x.deadline);
  const Situation start = x.situation().after(*x.problem, by_first).after(*x.problem, by_second), on = start.after(y);
  const int root = x.node(closed, -1, sense_y, start), off = x.node(closed, root, other, start.after(~y));
  const int first = x.node(closed, root, sense_a, on);
  const int second = x.node(closed, first, sense_b, on.after(~a));
  const int by_a = x.node(closed, first, other, on.after(a));
  const int by_b = x.node(closed, second, other, on.after(~a).after(b));
  const int by_c = x.node(closed, second, finish, on.after(~a).after(~b));
  x.graph.nodes[root].next = {off, first};
  x.graph.nodes[first].next = {second, by_a};
  x.graph.nodes[second].next = {by_c, by_b};
  for (int leaf : {off, by_a, by_b, by_c}) {
    x.reach_goal(closed, leaf);
  }
  CHECK(closed.requirements(first)->observations->at(c) == Sets{{~a, ~b}});
  CHECK(closed.requirements(root)->observations->at(c) == Sets{{~a, ~b, y}});
}

TEST_CASE("a hidden fact that an action has set is no longer hidden") {
  // The plan sets p and so needs nothing; it serves where p is known, too.
  const Literal p(0, true), q(1, true);
  Fixture x({"p", "q"});
  x.problem->goal = x.problem->formulas.conjunction({p, q});
  const int sense_q = x.sense(q), set_p = x.act(always, {p}), set_q = x.act(~q, {q});
  ClosedNodes closed(*x.problem, x.deadline);
  const Situation s0 = x.situation(), s1 = s0.after(*x.problem, set_p);
  const int first = x.node(closed, -1, set_p, s0);
  const int look = x.node(closed, first, sense_q, s1);
  const int fix = x.node(closed, look, set_q, s1.after(~q));
  x.graph.nodes[first].next[0] = look;
  x.graph.nodes[look].next[0] = fix;
  x.reach_goal(closed, fix);
  x.reach_goal(closed, look, 1);
  CHECK(closed.find(s1) == look);
  CHECK(closed.requirements(look)->known.literals() == std::vector<Literal>{p});
  CHECK(closed.requirements(first)->known.literals().empty());
  CHECK(closed.requirements(first)->hidden == std::vector<int>{1});
  CHECK(closed.find(s0.after(~p)) == first);
  CHECK(closed.find(s0.after(q)) == std::nullopt);  // q is not hidden there; the plan would observe a known value
}

TEST_CASE("what decides the effects on needed facts is needed, and a node where nothing decides them is not reused") {
  // The plan does `act` and then needs p, or not p, or senses the hidden fact h to reach the goal either way.
  const Literal c(0, true), d(1, true), p(2, true), h(3, true), done(4, true);
  const auto needs = [&](const std::vector<Literal>& known, Formula then, const std::vector<Effect>& effects) {
    Fixture x({"c", "d", "p", "h", "done"});
    x.problem->initial.known.insert(~done);
    for (Literal l : known) x.problem->initial.known.insert(l);
    x.problem->goal = done;
    const int act = x.act_if(always, effects), finish = x.act(then, {done}), look = x.sense(h);
    const int if_h = x.act(h, {done}), if_not_h = x.act(~h, {done});
    ClosedNodes closed(*x.problem, x.deadline);
    const Situation s0 = x.situation(), s1 = s0.after(*x.problem, act);
    const int first = x.node(closed, -1, act, s0);
    const int second = x.node(closed, first, then == Formula(h) ? look : finish, s1);
    x.graph.nodes[first].next[0] = second;
    std::vector<int> last{second};
    if (then == Formula(h)) {
      last = {x.node(closed, second, if_not_h, s1.after(~h)), x.node(closed, second, if_h, s1.after(h))};
      x.graph.nodes[second].next = {last[0], last[1]};
    }
    for (int n : last) {
      x.reach_goal(closed, n);
    }
    REQUIRE(closed.requirements(second));
    return closed.requirements(first) ? std::optional(closed.requirements(first)->known.literals()) : std::nullopt;
  };
  using Known = std::vector<Literal>;
  CHECK(needs({c, d, ~p}, p, {{c, p}, {d, h}}) == Known{c});  // what happens to h does not matter
  CHECK(needs({c, d, p}, p, {{~c, ~p}}) == Known{c, p});
  CHECK(needs({c, d, p}, ~p, {{~c, p}, {d, ~p}}) == Known{c, d});
  CHECK(needs({c, d, ~p}, ~p, {{~c, p}, {~d, ~p}}) == Known{c, ~p});
  CHECK(needs({c, p}, p, {{d, p}}) == Known{p});
  CHECK(needs({c, d}, h, {{~c, h}, {~d, ~h}}) == Known{c, d});
  // Adding wins over deleting, whatever c is. In the last two cases h may not be what it was.
  CHECK(needs({p}, p, {{c, ~p}, {always, p}}) == Known{});
  CHECK(needs({~p}, h, {{c, h}}) == std::nullopt);
  CHECK(needs({c, ~h}, h, {{d, h}}) == std::nullopt);
}

TEST_CASE("a condition that is not known is not known for the next effect either") {
  // The goal needs p and q, and c makes both true. p holds before, so it needs no c, but q does not.
  const Literal c(0, true), p(1, true), q(2, true);
  Fixture x({"c", "p", "q"});
  x.problem->initial.known.insert(p);
  x.problem->initial.known.insert(~q);
  x.problem->goal = x.problem->formulas.conjunction({p, q});
  const int act = x.act_if(always, {{c, p}, {c, q}});
  LiteralSet known(3);
  for (Literal l : {p, q}) known.insert(l);
  for (bool is_recorded : {false, true}) {
    LiteralSet before = x.problem->initial.known;
    if (is_recorded) before.insert(c);
    ClosedNodes closed(*x.problem, x.deadline);
    x.graph.nodes.clear();
    const int n = x.node(closed, -1, act, x.situation(), before);
    x.graph.nodes[n].next[0] = kGoal;
    closed.goal_reached(x.graph, n, 0, known);
    CHECK(closed.requirements(n).has_value() == is_recorded);
  }
}

TEST_CASE("a conclusion that was not recorded does not count as a fact that was true before") {
  // Where p is false, c is true, but F(n) lacks that. After "if c then p" the plan needs p. The same with "not p".
  const Literal c(0, true), done(2, true);
  for (Literal p : {Literal(1, true), Literal(1, false)}) {
    Fixture x({"c", "p", "done"});
    x.problem->initial.known.insert(~done);
    x.problem->initial.constraints = {x.problem->formulas.disjunction({c, p})};
    x.problem->goal = done;
    const int sense_p = x.sense(p), make_p = x.act_if(always, {{c, p}}), finish = x.act(p, {done});
    ClosedNodes closed(*x.problem, x.deadline);
    const Situation s0 = x.situation(), without = s0.after(~p);
    const int root = x.node(closed, -1, sense_p, s0);
    LiteralSet recorded(3);
    recorded.insert(~p);
    const int make = x.node(closed, root, make_p, without, recorded);
    const int last = x.node(closed, make, finish, without.after(*x.problem, make_p));
    const int direct = x.node(closed, root, finish, s0.after(p));
    x.graph.nodes[root].next[p.value()] = direct;
    x.graph.nodes[root].next[!p.value()] = make;
    x.graph.nodes[make].next[0] = last;
    for (int n : {last, direct}) x.reach_goal(closed, n);
    CHECK(closed.requirements(last));
    CHECK_FALSE(closed.requirements(make));
    CHECK_FALSE(closed.requirements(root));
  }
}

TEST_CASE("a compound condition of an effect needs what proves it or what refutes it") {
  const Literal c(0, true), d(1, true), e(2, true), p(3, true);
  using Known = std::vector<Literal>;
  /// What a plan of one action needs that leads to `goal`.
  const auto needs = [&](const Known& known, const Known& goal, const auto& effects) {
    Fixture x({"c", "d", "e", "p"});
    for (Literal l : known) x.problem->initial.known.insert(l);
    x.problem->goal = x.problem->formulas.conjunction({goal.begin(), goal.end()});
    const int act = x.act_if(always, effects(x.problem->formulas));
    ClosedNodes closed(*x.problem, x.deadline);
    const int n = x.node(closed, -1, act, x.situation());
    x.reach_goal(closed, n);
    REQUIRE(closed.requirements(n));
    return closed.requirements(n)->known.literals();
  };
  using Effects = std::vector<Effect>;
  CHECK(needs({c, ~d, e, ~p}, {p}, [&](FormulaPool& f) { return Effects{{f.disjunction({c, d}), p}}; }) == Known{c});
  CHECK(needs({~c, d, e, ~p}, {p},
              [&](FormulaPool& f) { return Effects{{f.disjunction({c, f.conjunction({d, e})}), p}}; }) == Known{d, e});
  CHECK(needs({c, ~d, e, p}, {p}, [&](FormulaPool& f) { return Effects{{f.conjunction({c, d}), ~p}}; }) ==
        Known{~d, p});
  CHECK(needs({c, ~d, e, p}, {e, p}, [&](FormulaPool&) { return Effects{{d, ~e}, {d, p}}; }) == Known{~d, e, p});
  // One effect changes what decides another one, in either order of the facts. Adding wins over deleting.
  CHECK(needs({c, d, e, ~p}, {p}, [&](FormulaPool&) { return Effects{{c, p}, {always, ~c}}; }) == Known{c});
  CHECK(needs({~c, d, e, p}, {c}, [&](FormulaPool&) { return Effects{{p, c}, {always, ~p}}; }) == Known{p});
  CHECK(needs({~c, d, e, ~p}, {~p}, [&](FormulaPool&) { return Effects{{c, p}, {always, c}}; }) == Known{~c, ~p});
  CHECK(needs({~c, d, e, p}, {~p}, [&](FormulaPool&) { return Effects{{always, ~p}, {c, p}}; }) == Known{~c});
}

TEST_CASE("an action before observations has to leave alone what they are about") {
  // q implies p, and not q implies r. The plan moves, senses q, and then needs p or r. It was made where c is false.
  // Where c is true, the move also changes one of the three facts, and then q tells something wrong.
  const Literal c(0, true), q(1, true), p(2, true), r(3, true), at(4, true), done(5, true);
  for (Literal changed : {q, ~q, ~p, ~r}) {
    Fixture x({"c", "q", "p", "r", "at", "done"});
    FormulaPool& pool = x.problem->formulas;
    for (Literal l : {~at, ~done}) x.problem->initial.known.insert(l);
    x.problem->initial.constraints = {pool.disjunction({~q, p}), pool.disjunction({q, r})};
    x.problem->goal = done;
    const int move = x.act_if(~at, {{always, at}, {c, changed}}), look = x.sense(q, at);
    const int by_p = x.act(p, {done}), by_r = x.act(r, {done});
    ClosedNodes closed(*x.problem, x.deadline);
    const Situation s0 = x.situation().after(~c), s1 = s0.after(*x.problem, move);
    const int first = x.node(closed, -1, move, s0), second = x.node(closed, first, look, s1);
    const int if_not_q = x.node(closed, second, by_r, s1.after(~q)), if_q = x.node(closed, second, by_p, s1.after(q));
    x.graph.nodes[first].next[0] = second;
    x.graph.nodes[second].next = {if_not_q, if_q};
    for (int n : {if_not_q, if_q}) x.reach_goal(closed, n);
    CHECK(closed.requirements(first)->known.literals() == std::vector<Literal>{~c, ~at});
    CHECK(closed.requirements(first)->hidden == std::vector<int>{1, 2, 3});
    CHECK(closed.find(s0) == first);
    CHECK_FALSE(closed.find(x.situation().after(c)));
  }
}

TEST_CASE("many observations have to prove a literal together, also a negated one") {
  // The plan senses three facts, and if all are true it needs "not p". It was made where c holds.
  const Literal c(0, true), p(4, true), done(5, true);
  const std::vector<Literal> seen{Literal(1, true), Literal(2, true), Literal(3, true)};
  const Literal x1(6, true), x2(7, true);  // are about something else
  Fixture x({"c", "1", "2", "3", "p", "done", "x1", "x2"});
  x.problem->initial.known.insert(~done);
  x.problem->initial.constraints = {x.problem->formulas.disjunction({x1, x2}),
                                    x.problem->formulas.disjunction({~c, ~seen[0], ~seen[1], ~seen[2], ~p})};
  x.problem->goal = done;
  const int finish = x.act(~p, {done});
  std::vector<int> look, otherwise;
  for (Literal l : seen) {
    look.push_back(x.sense(l));
    otherwise.push_back(x.act(~l, {done}));
  }
  ClosedNodes closed(*x.problem, x.deadline);
  Situation at = x.situation().after(c);
  std::vector<int> path, leaves;
  for (std::size_t i = 0; i < seen.size(); ++i) {
    path.push_back(x.node(closed, i == 0 ? -1 : path.back(), look[i], at));
    if (i > 0) x.graph.nodes[path[i - 1]].next[1] = path[i];
    leaves.push_back(x.node(closed, path[i], otherwise[i], at.after(~seen[i])));
    x.graph.nodes[path[i]].next[0] = leaves.back();
    at = at.after(seen[i]);
  }
  leaves.push_back(x.node(closed, path.back(), finish, at));
  x.graph.nodes[path.back()].next[1] = leaves.back();
  for (int n : leaves) x.reach_goal(closed, n);
  REQUIRE(closed.requirements(path.front()));
  CHECK(closed.requirements(path.front())->known.literals().empty());
  CHECK(closed.requirements(path.front())->observations->at(~p) == Sets{seen});
  CHECK(closed.find(x.situation().after(c)) == path.front());
  CHECK_FALSE(closed.find(x.situation().after(~c)));
}

TEST_CASE("a goal needs what is known where it is reached") {
  // One of d and e holds, and the goal is e or f. Where d is false, e holds; otherwise an action makes f true.
  const Literal d(0, true), e(1, true), f(2, true), other(3, true);
  Fixture x({"d", "e", "f", "other"});
  x.problem->initial.known.insert(~f);
  x.problem->initial.oneofs = {{d, e}};
  x.problem->goal = x.problem->formulas.disjunction({e, f});
  const int look = x.sense(d), make_f = x.act(d, {f});
  ClosedNodes closed(*x.problem, x.deadline);
  const Situation s0 = x.situation();
  const int first = x.node(closed, -1, look, s0), fix = x.node(closed, first, make_f, s0.after(d));
  x.graph.nodes[first].next[1] = fix;
  x.reach_goal(closed, fix);
  x.reach_goal(closed, first, 0);
  REQUIRE(closed.requirements(first));
  CHECK(closed.requirements(first)->known.literals().empty());
  CHECK(closed.requirements(first)->observations->at(e) == Sets{{~d}});
  CHECK(closed.find(s0.after(other)) == first);

  // The goal is known after both outcomes, but for different reasons: q implies a, and "not q" implies b.
  const Literal q0(0, true), a(1, true), b(2, true);
  Fixture z({"q", "a", "b"});
  z.problem->initial.constraints = {z.problem->formulas.disjunction({~q0, a}),
                                    z.problem->formulas.disjunction({q0, b})};
  z.problem->goal = z.problem->formulas.disjunction({a, b});
  const int sense_q = z.sense(q0);
  ClosedNodes either(*z.problem, z.deadline);
  const int m = z.node(either, -1, sense_q, z.situation());
  for (int value : {0, 1}) z.reach_goal(either, m, value);
  REQUIRE(either.requirements(m));
  CHECK(*either.requirements(m)->observations == ClosedNodes::Proofs{{a, {{q0}}}, {b, {{~q0}}}});

  // Without a disjunction it needs all its literals, also one that is known without being recorded.
  const Literal p(0, true), q(1, true);
  Fixture y({"p", "q"});
  y.problem->initial.known.insert(p);
  y.problem->goal = y.problem->formulas.conjunction({p, q});
  const int set_q = y.act(always, {q});
  ClosedNodes literals(*y.problem, y.deadline);
  const int n = y.node(literals, -1, set_q, y.situation());
  y.graph.nodes[n].next[0] = kGoal;
  literals.goal_reached(y.graph, n, 0, LiteralSet(2));
  REQUIRE(literals.requirements(n));
  CHECK(literals.requirements(n)->known.literals() == std::vector<Literal>{p});
}

TEST_CASE("a sensing action needs what proves its precondition, and a plan that an outcome makes wrong is not reused") {
  const Literal p(0, true), q(1, true), r(2, true);
  Fixture x({"p", "q", "r"});
  for (Literal l : {p, ~r}) x.problem->initial.known.insert(l);
  x.problem->goal = p;
  const int look = x.sense(q, x.problem->formulas.disjunction({r, p}));
  ClosedNodes closed(*x.problem, x.deadline);
  const int n = x.node(closed, -1, look, x.situation());
  for (int value : {0, 1}) x.reach_goal(closed, n, value);
  CHECK(closed.requirements(n)->known.literals() == std::vector<Literal>{p});

  // The goal is q or "not q", which is known. A plan that senses q anyway is right there, but not where q is hidden.
  for (Literal goal : {Literal(0, true), Literal(0, false)}) {
    Fixture y({"q"});
    y.problem->goal = goal;
    const int again = y.sense(goal);
    ClosedNodes other(*y.problem, y.deadline);
    const Situation where_known = y.situation().after(goal);
    const int m = y.node(other, -1, again, where_known);
    y.graph.nodes[m].next = {kGoal, kGoal};
    for (int value : {0, 1}) other.goal_reached(y.graph, m, value, where_known.belief->known());
    CHECK_FALSE(other.requirements(m));
  }
}

TEST_CASE("a part is not reused where it would observe what is known, although it would be valid") {
  // r implies p, and not r implies s. The plan moves, senses q, which does not matter, then r, and needs p or s.
  const Literal q(0, true), r(1, true), p(2, true), s(3, true), at(4, true), done(5, true);
  Fixture x({"q", "r", "p", "s", "at", "done"});
  FormulaPool& pool = x.problem->formulas;
  for (Literal l : {~at, ~done}) x.problem->initial.known.insert(l);
  x.problem->initial.constraints = {pool.disjunction({~r, p}), pool.disjunction({r, s})};
  x.problem->goal = done;
  const int move = x.act(~at, {at}), sense_q = x.sense(q, at), sense_r = x.sense(r, at);
  const int by_p = x.act(p, {done}), by_s = x.act(s, {done});
  ClosedNodes closed(*x.problem, x.deadline);
  const Situation s0 = x.situation(), s1 = s0.after(*x.problem, move), s2 = s1.after(q);
  const int first = x.node(closed, -1, move, s0), second = x.node(closed, first, sense_q, s1);
  const int third = x.node(closed, second, sense_r, s2);
  const int if_not_r = x.node(closed, third, by_s, s2.after(~r)), if_r = x.node(closed, third, by_p, s2.after(r));
  x.graph.nodes[first].next[0] = second;
  x.graph.nodes[second].next = {third, third};
  x.graph.nodes[third].next = {if_not_r, if_r};
  for (int n : {if_not_r, if_r}) x.reach_goal(closed, n);
  CHECK(closed.find(s0) == first);
  CHECK(closed.find(s1.after(~q)) == third);
  for (Literal known : {q, ~q}) CHECK_FALSE(closed.find(s0.after(known)));
}

TEST_CASE("facts that are never hidden do not connect others, and those that can become so do") {
  // The plan senses a, and then b, which proves p. An action that it does not use changes a and p if a condition on k
  // holds; k is known unless another action makes it depend on b.
  const Literal a(0, true), b(1, true), p(2, true), k(3, true), m(4, true);
  for (bool compound : {false, true}) {
    for (bool can_be_hidden : {false, true}) {
      Fixture x({"a", "b", "p", "k", "m"});
      FormulaPool& pool = x.problem->formulas;
      for (Literal l : {k, m}) x.problem->initial.known.insert(l);
      x.problem->initial.constraints = {pool.disjunction({~b, p})};
      x.problem->goal = p;
      const Formula if_k = compound ? pool.disjunction({~m, pool.conjunction({m, ~k})}) : Formula(k);
      x.act_if(always, {{if_k, a}, {~if_k, p}});
      if (can_be_hidden) x.act_if(always, {{b, ~k}});
      const int sense_a = x.sense(a), sense_b = x.sense(b), make = x.act(always, {p});
      ClosedNodes closed(*x.problem, x.deadline);
      const Situation s0 = x.situation(), s1 = s0.after(a);
      const int first = x.node(closed, -1, sense_a, s0), second = x.node(closed, first, sense_b, s1);
      const int direct = x.node(closed, first, make, s0.after(~a)), fix = x.node(closed, second, make, s1.after(~b));
      x.graph.nodes[first].next = {direct, second};
      x.graph.nodes[second].next[0] = fix;
      x.reach_goal(closed, second, 1);
      for (int n : {direct, fix}) x.reach_goal(closed, n);
      CHECK(closed.requirements(first)->observations->at(p) == (can_be_hidden ? Sets{{a, b}} : Sets{{b}}));
    }
  }
}

TEST_CASE("a precondition or a goal that is no conjunction needs what proves it") {
  const Literal p(0, true), q(1, true), r(2, true), done(3, true);
  Fixture x({"p", "q", "r", "done"});
  FormulaPool& pool = x.problem->formulas;
  for (Literal l : {p, q, ~r, ~done}) x.problem->initial.known.insert(l);
  x.problem->goal = pool.conjunction({pool.disjunction({r, done}), pool.disjunction({p, ~q})});
  const int finish = x.act(pool.conjunction({q, pool.disjunction({r, p})}), {done});
  ClosedNodes closed(*x.problem, x.deadline);
  const Situation s0 = x.situation();
  const int n = x.node(closed, -1, finish, s0);
  x.reach_goal(closed, n);
  CHECK(closed.requirements(n)->known.literals() == std::vector<Literal>{p, q});

  // It is known that h or i holds, but not which of them.
  const Literal h(0, true), i(1, true);
  Fixture y({"h", "i", "done", "seen"});
  y.problem->initial.constraints = {y.problem->formulas.disjunction({h, i})};
  const Formula one_of_them = y.problem->formulas.disjunction({h, i});
  y.problem->goal = y.problem->formulas.conjunction({Literal(2, true), one_of_them});
  const int end = y.act(always, {Literal(2, true)}), look = y.sense(Literal(3, true), one_of_them);
  const int act = y.act(one_of_them, {Literal(3, true)});
  ClosedNodes open(*y.problem, y.deadline);
  const int m = y.node(open, -1, end, y.situation());
  y.reach_goal(open, m);
  CHECK_FALSE(open.requirements(m));
  y.problem->goal = Formula(true);
  const int k = y.node(open, -1, look, y.situation());
  for (int value : {0, 1}) y.reach_goal(open, k, value);
  CHECK_FALSE(open.requirements(k));
  const int l = y.node(open, -1, act, y.situation());
  y.reach_goal(open, l);
  CHECK_FALSE(open.requirements(l));
}

TEST_CASE("a needed literal that is known without being recorded is treated as reasoned about") {
  // The node's record of known literals lacks p and r although they are entailed. No constraint connects r to what the
  // plan senses.
  const Literal p(0, true), q(1, true), done(2, true), r(3, true), s(4, true);
  Fixture x({"p", "q", "done", "r", "s"});
  FormulaPool& pool = x.problem->formulas;
  x.problem->initial.known.insert(~done);
  x.problem->initial.constraints = {pool.disjunction({p, q}), pool.disjunction({p, ~q}), pool.disjunction({r, s}),
                                    pool.disjunction({r, ~s})};
  x.problem->goal = done;
  const int sense_q = x.sense(q), finish = x.act(pool.conjunction({p, r}), {done});
  ClosedNodes closed(*x.problem, x.deadline);
  const Situation s0 = x.situation();
  x.node(closed, -1, sense_q, s0, LiteralSet(5));
  for (int value : {0, 1}) {
    x.graph.nodes[0].next[value] = x.node(closed, 0, finish, s0.after(Literal(1, value == 1)));
  }
  for (int n : {1, 2}) x.reach_goal(closed, n);
  CHECK(closed.requirements(0)->known.literals().empty());
  CHECK(closed.requirements(0)->hidden == std::vector<int>{0, 1, 3});
  for (Literal needed : {p, r}) CHECK(closed.requirements(0)->observations->at(needed) == Sets{{q}, {~q}});
}
