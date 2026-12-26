// SPDX-License-Identifier: GPL-3.0-or-later
#include "cpor/closed_nodes.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <memory>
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

  /// Adds a node that is attached to `parent` and was planned in `at`.
  int node(ClosedNodes& closed, int parent, int action, const Situation& at) {
    const int number = static_cast<int>(graph.nodes.size());
    graph.nodes.push_back({action});
    closed.add(parent, at.belief->known());
    return number;
  }

  std::shared_ptr<Problem> problem;
  PlanGraph graph;
  int polls = 0;
  Deadline deadline{[this] { ++polls; }, std::chrono::milliseconds(0)};
};

}  // namespace

TEST_CASE("an action needs its precondition and what the rest needs except its effects") {
  const Literal p(0, true), q(1, true), r(2, true);
  Fixture f({"p", "q", "r"});
  for (Literal l : {p, ~q, r}) f.problem->initial.known.insert(l);
  const int a = f.act(p, {q, ~p});
  f.problem->goal = f.problem->formulas.conjunction({q, ~p, r});
  ClosedNodes closed(*f.problem, f.deadline);
  const int n = f.node(closed, -1, a, f.situation());
  CHECK_FALSE(closed.requirements(n));
  CHECK_FALSE(closed.find(f.situation()));
  f.graph.nodes[n].next[0] = kGoal;
  closed.successor_closed(f.graph, n);
  REQUIRE(closed.requirements(n));
  CHECK(closed.requirements(n)->known.literals() == std::vector<Literal>{p, r});
  CHECK(closed.requirements(n)->hidden.empty());
  CHECK(closed.requirements(n)->observations->empty());
  CHECK(closed.find(f.situation()) == n);
  CHECK_FALSE(closed.find(f.situation().after(*f.problem, a)));  // p is not known there
}

TEST_CASE("the doors of CPOR Example 5.2") {
  // One of d, e, f is unlocked. The plan climbs up to them, tries d, then e, and then goes through f without trying it.
  const Literal d(0, true), e(1, true), f(2, true), below(3, true), at(4, true), up(5, true);
  Fixture x({"d", "e", "f", "below", "at", "up"});
  for (Literal l : {below, ~at, ~up}) x.problem->initial.known.insert(l);
  x.problem->initial.oneofs = {{d, e, f}};
  x.problem->goal = up;
  const int climb = x.act(below, {at, ~below});
  const int try_d = x.sense(d, at), try_e = x.sense(e, at);
  const auto through = [&](Literal door) { return x.act(x.problem->formulas.conjunction({at, door}), {up, ~at}); };
  const int go_d = through(d), go_e = through(e), go_f = through(f);

  ClosedNodes closed(*x.problem, x.deadline);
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
  const auto finish = [&](int node) {
    x.graph.nodes[node].next[0] = kGoal;
    closed.successor_closed(x.graph, node);
  };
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
  CHECK(x.polls == 3 + 1);  // it closes three nodes, and there is one set of observations
  CHECK(closed.requirements(first)->known.literals() == std::vector<Literal>{at});
  CHECK(closed.requirements(root)->known.literals() == std::vector<Literal>{below});
  for (int node : {first, root}) {
    CHECK(closed.requirements(node)->hidden == std::vector<int>{0, 1, 2});
    CHECK(closed.requirements(node)->observations->at(f) == Sets{{~d, ~e}});
  }
  CHECK(closed.find(start) == root);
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
      x.graph.nodes[leaf].next[0] = kGoal;
      leaves.push_back(leaf);
    }
  }
  for (int leaf : leaves) closed.successor_closed(x.graph, leaf);

  CHECK(closed.requirements(root)->observations->at(p) == Sets{{~q, s}, {q, r}});
  CHECK(closed.find(with_c) == root);
  CHECK_FALSE(closed.find(x.situation().after(~c)));
  CHECK_FALSE(closed.find(x.situation()));
}

TEST_CASE("both outcomes of a sensing action count if they lead to the same node") {
  // The plan senses q, whatever that shows goes on with sensing r, and then needs p. It was made where c holds; where
  // c is false, r proves p only together with q. So r alone has to prove p.
  const Literal c(0, true), q(1, true), r(2, true), p(3, true), done(4, true);
  Fixture x({"c", "q", "r", "p", "done"});
  FormulaPool& pool = x.problem->formulas;
  x.problem->initial.known.insert(~done);
  x.problem->initial.constraints = {pool.disjunction({~c, ~r, p}), pool.disjunction({~q, ~r, p})};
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
    x.graph.nodes[leaf].next[0] = kGoal;
    closed.successor_closed(x.graph, leaf);
  }
  CHECK(closed.requirements(root)->observations->at(p) == Sets{{r}});
  CHECK(closed.find(with_c) == shared);
  CHECK_FALSE(closed.find(x.situation().after(~c)));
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
      x.graph.nodes[look].next = {last.back(), kGoal};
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
      x.graph.nodes[n].next[0] = kGoal;
      closed.successor_closed(x.graph, n);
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
  // Two actions turned the light y on, by a or by b or c. The plan senses a, then b, and if both are false it needs c.
  const Literal a(0, true), b(1, true), c(2, true), y(3, true), done(4, true);
  Fixture x({"a", "b", "c", "y", "done"});
  for (Literal l : {~y, ~done}) x.problem->initial.known.insert(l);
  x.problem->goal = done;
  const int by_first = x.act_if(always, {{a, y}}), by_second = x.act_if(always, {{b, y}, {c, y}});
  const int sense_a = x.sense(a), sense_b = x.sense(b), finish = x.act(c, {done}), other = x.act(always, {done});
  ClosedNodes closed(*x.problem, x.deadline);
  const Situation on = x.situation().after(*x.problem, by_first).after(*x.problem, by_second).after(y);
  const int first = x.node(closed, -1, sense_a, on);
  const int second = x.node(closed, first, sense_b, on.after(~a));
  const int by_a = x.node(closed, first, other, on.after(a));
  const int by_b = x.node(closed, second, other, on.after(~a).after(b));
  const int by_c = x.node(closed, second, finish, on.after(~a).after(~b));
  x.graph.nodes[first].next = {second, by_a};
  x.graph.nodes[second].next = {by_c, by_b};
  for (int leaf : {by_a, by_b, by_c}) {
    x.graph.nodes[leaf].next[0] = kGoal;
    closed.successor_closed(x.graph, leaf);
  }
  CHECK(closed.requirements(first)->observations->at(c) == Sets{{~a, ~b}});
}

TEST_CASE("a hidden fact that an action has set is no longer hidden") {
  // The plan sets p and so needs nothing; it serves where p is known, too.
  const Literal p(0, true), q(1, true);
  Fixture x({"p", "q"});
  x.problem->goal = x.problem->formulas.conjunction({p, q});
  const int sense_q = x.sense(q), set_p = x.act(always, {p}), set_q = x.act(always, {q});
  ClosedNodes closed(*x.problem, x.deadline);
  const Situation s0 = x.situation(), s1 = s0.after(*x.problem, set_p);
  const int first = x.node(closed, -1, set_p, s0);
  const int look = x.node(closed, first, sense_q, s1);
  const int fix = x.node(closed, look, set_q, s1.after(~q));
  x.graph.nodes[first].next[0] = look;
  x.graph.nodes[look].next = {fix, kGoal};
  x.graph.nodes[fix].next[0] = kGoal;
  closed.successor_closed(x.graph, fix);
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
      x.graph.nodes[n].next[0] = kGoal;
      closed.successor_closed(x.graph, n);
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

TEST_CASE("a conclusion that was not recorded does not count as a fact that was true before") {
  // Where p is false, c is true, but F(n) lacks that. After "if c then p" the plan needs p. It would be wrong to say
  // that p was needed before, because sensing p drops that.
  const Literal c(0, true), p(1, true), done(2, true);
  Fixture x({"c", "p", "done"});
  x.problem->initial.known.insert(~done);
  x.problem->initial.constraints = {x.problem->formulas.disjunction({c, p})};
  x.problem->goal = done;
  const int sense_p = x.sense(p), make_p = x.act_if(always, {{c, p}}), finish = x.act(p, {done});
  ClosedNodes closed(*x.problem, x.deadline);
  const Situation s0 = x.situation(), without = s0.after(~p), made = without.after(*x.problem, make_p);
  const int root = x.node(closed, -1, sense_p, s0);
  LiteralSet recorded(3);
  recorded.insert(~p);
  x.graph.nodes.push_back({make_p});
  closed.add(root, recorded);
  const int last = x.node(closed, 1, finish, made), direct = x.node(closed, root, finish, s0.after(p));
  x.graph.nodes[root].next = {1, direct};
  x.graph.nodes[1].next[0] = last;
  for (int n : {last, direct}) {
    x.graph.nodes[n].next[0] = kGoal;
    closed.successor_closed(x.graph, n);
  }
  CHECK(closed.requirements(last));
  CHECK_FALSE(closed.requirements(1));
  CHECK_FALSE(closed.requirements(root));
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
  x.graph.nodes[n].next[0] = kGoal;
  closed.successor_closed(x.graph, n);
  CHECK(closed.requirements(n)->known.literals() == std::vector<Literal>{p, q});

  // It is known that h or i holds, but not which of them.
  const Literal h(0, true), i(1, true);
  Fixture y({"h", "i", "done"});
  y.problem->initial.constraints = {y.problem->formulas.disjunction({h, i})};
  y.problem->goal = y.problem->formulas.conjunction({Literal(2, true), y.problem->formulas.disjunction({h, i})});
  const int end = y.act(always, {Literal(2, true)});
  ClosedNodes open(*y.problem, y.deadline);
  const int m = y.node(open, -1, end, y.situation());
  y.graph.nodes[m].next[0] = kGoal;
  open.successor_closed(y.graph, m);
  CHECK_FALSE(open.requirements(m));
}

TEST_CASE("a needed literal that is known without being recorded is treated as reasoned about") {
  // The node's record of known literals lacks p although it is entailed.
  const Literal p(0, true), q(1, true), done(2, true);
  Fixture x({"p", "q", "done"});
  x.problem->initial.known.insert(~done);
  x.problem->initial.constraints = {x.problem->formulas.disjunction({p, q}), x.problem->formulas.disjunction({p, ~q})};
  x.problem->goal = done;
  const int sense_q = x.sense(q), finish = x.act(p, {done});
  ClosedNodes closed(*x.problem, x.deadline);
  const Situation s0 = x.situation();
  x.graph.nodes.push_back({sense_q});
  closed.add(-1, LiteralSet(3));
  for (int value : {0, 1}) {
    const int n = x.node(closed, 0, finish, s0.after(Literal(1, value == 1)));
    x.graph.nodes[0].next[value] = n;
    x.graph.nodes[n].next[0] = kGoal;
  }
  for (int n : {1, 2}) closed.successor_closed(x.graph, n);
  CHECK(closed.requirements(0)->known.literals().empty());
  CHECK(closed.requirements(0)->hidden == std::vector<int>{0, 1});
  CHECK(closed.requirements(0)->observations->at(p) == Sets{{~q}, {q}});
}
