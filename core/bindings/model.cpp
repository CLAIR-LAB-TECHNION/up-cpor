// SPDX-License-Identifier: GPL-3.0-or-later
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "bindings/bindings.hpp"
#include "model/problem.hpp"
#include "model/state.hpp"
#include "model/transition.hpp"

namespace py = pybind11;

namespace cpor::bindings {

namespace {

using Postfix = std::vector<int>;

void check_fact(int fact, int facts) {
  if (fact < 0 || fact >= facts) throw py::index_error("no such fact");
}

void add_action(Problem& problem, std::string name, const Postfix& precondition,
                const std::vector<std::pair<Postfix, Literal>>& effects) {
  std::vector<Effect> parsed;
  for (const auto& [condition, literal] : effects) {
    check_fact(literal.fact(), problem.facts());
    parsed.push_back({problem.formulas.from_postfix(condition), literal});
  }
  problem.add_action(std::move(name), problem.formulas.from_postfix(precondition), parsed);
}

void add_sensing_action(Problem& problem, std::string name, const Postfix& precondition, int observed) {
  check_fact(observed, problem.facts());
  problem.add_sensing_action(std::move(name), problem.formulas.from_postfix(precondition), observed);
}

void add_oneof(Problem& problem, std::vector<Literal> literals) {
  for (Literal l : literals) check_fact(l.fact(), problem.facts());
  problem.initial.oneofs.push_back(std::move(literals));
}

}  // namespace

void bind_model(py::module_& m) {
  m.attr("NOT") = FormulaPool::kNot;
  m.def("conjunction_token", &FormulaPool::conjunction_token, py::arg("operands"));
  m.def("disjunction_token", &FormulaPool::disjunction_token, py::arg("operands"));

  py::class_<Literal>(m, "Literal")
      .def(py::init<int, bool>(), py::arg("fact"), py::arg("value"))
      .def_property_readonly("fact", &Literal::fact)
      .def_property_readonly("value", &Literal::value)
      .def_property_readonly("code", &Literal::code)
      .def("__invert__", &Literal::operator~)
      .def(
          "__eq__", [](Literal a, Literal b) { return a == b; }, py::is_operator())
      .def("__hash__", &Literal::code)
      .def("__repr__",
           [](Literal l) { return "Literal(" + std::to_string(l.fact()) + (l.value() ? ", True)" : ", False)"); });

  py::class_<LiteralSet>(m, "LiteralSet")
      .def(py::init([](int facts, const std::vector<Literal>& literals) {
             LiteralSet set(facts);
             for (Literal l : literals) {
               check_fact(l.fact(), facts);
               set.insert(l);
             }
             return set;
           }),
           py::arg("facts"), py::arg("literals"))
      .def("literals", &LiteralSet::literals)
      .def("__contains__", [](const LiteralSet& set, Literal l) {
        check_fact(l.fact(), set.facts());
        return set.contains(l);
      });

  py::class_<State>(m, "State")
      .def(py::init([](const std::vector<bool>& values) {
             State state(static_cast<int>(values.size()));
             for (std::size_t p = 0; p < values.size(); ++p) state.assign({static_cast<int>(p), values[p]});
             return state;
           }),
           py::arg("values"))
      .def("__len__", &State::facts)
      .def("__getitem__",
           [](const State& state, int fact) {
             check_fact(fact, state.facts());
             return state[fact];
           })
      .def(
          "__eq__", [](const State& a, const State& b) { return a == b; }, py::is_operator())
      .def("__hash__", &State::hash);

  py::class_<World>(m, "World")
      .def(py::init<State, State>(), py::arg("initial"), py::arg("current"))
      .def_readonly("initial", &World::initial, kCopied)
      .def_readonly("current", &World::current, kCopied)
      .def("__eq__", [](const World& a, const World& b) { return a == b; }, py::is_operator());

  py::class_<Formula>(m, "Formula")
      .def(py::init<Literal>(), py::arg("literal"))
      .def("__invert__", &Formula::operator~)
      .def("__eq__", [](Formula a, Formula b) { return a == b; }, py::is_operator());

  py::class_<Write>(m, "Write")
      .def_readonly("fact", &Write::fact)
      .def_readonly("add_condition", &Write::add, kCopied)
      .def_readonly("delete_condition", &Write::del, kCopied);

  py::class_<Action>(m, "Action")
      .def_readonly("name", &Action::name)
      .def_readonly("precondition", &Action::precondition, kCopied)
      .def_readonly("writes", &Action::writes, kCopied)
      .def_readonly("observed", &Action::observed);

  py::class_<Problem, std::shared_ptr<Problem>>(
      m, "Problem",
      "A ground problem. Formulas are passed in the postfix notation of FormulaPool: a list of literal codes, NOT, and "
      "n-ary conjunction and disjunction tokens.")
      .def(py::init<std::vector<std::string>>(), py::arg("fact_names"))
      .def(
          "set_known",
          [](Problem& p, Literal l) {
            check_fact(l.fact(), p.facts());
            p.initial.known.insert(l);
          },
          py::arg("literal"), "Makes a literal true in every initial state.")
      .def(
          "add_constraint",
          [](Problem& p, const Postfix& f) { p.initial.constraints.push_back(p.formulas.from_postfix(f)); },
          py::arg("formula"), "Adds a formula that holds in every initial state.")
      .def("add_oneof", &add_oneof, py::arg("literals"), "Exactly one of the literals holds in every initial state.")
      .def("add_action", &add_action, py::arg("name"), py::arg("precondition"), py::arg("effects"),
           "Adds an action with effects (condition, literal).")
      .def("add_sensing_action", &add_sensing_action, py::arg("name"), py::arg("precondition"), py::arg("observed"))
      .def(
          "set_goal", [](Problem& p, const Postfix& f) { p.goal = p.formulas.from_postfix(f); }, py::arg("formula"))
      .def(
          "postfix", [](const Problem& p, Formula f) { return p.formulas.to_postfix(f); }, py::arg("formula"))
      .def(
          "text", [](const Problem& p, Formula f) { return text(p, p.formulas, f); }, py::arg("formula"),
          "The formula with the names of the facts.")
      .def(
          "is_hidden",
          [](const Problem& p, int fact) {
            check_fact(fact, p.facts());
            return p.is_hidden(fact);
          },
          py::arg("fact"))
      .def(
          "holds", [](const Problem& p, Formula f, const State& s) { return holds(p.formulas, f, s); },
          py::arg("formula"), py::arg("state"))
      .def(
          "action", [](const Problem& p, int action) -> const Action& { return p.actions.at(action); },
          py::arg("action"), kCopied)
      .def(
          "progress",
          [](const Problem& p, int action, const State& s) { return progress(p.formulas, p.actions.at(action), s); },
          py::arg("action"), py::arg("state"), "The state that an action leads to.")
      .def_readonly("fact_names", &Problem::fact_names)
      .def_readonly("actions", &Problem::actions, kCopied)
      .def_readonly("goal", &Problem::goal, kCopied)
      .def_property_readonly("known", [](const Problem& p) { return p.initial.known; })
      .def_property_readonly("constraints", [](const Problem& p) { return p.initial.constraints; })
      .def_property_readonly("oneofs", [](const Problem& p) { return p.initial.oneofs; });
}

}  // namespace cpor::bindings
