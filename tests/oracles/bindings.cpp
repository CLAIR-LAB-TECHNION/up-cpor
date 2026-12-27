// SPDX-License-Identifier: GPL-3.0-or-later
#include "bindings/bindings.hpp"

#include <cstdint>
#include <memory>
#include <stdexcept>

#include "oracles/bfs_planner.hpp"
#include "oracles/checked_belief.hpp"
#include "oracles/checked_planner.hpp"
#include "oracles/classical_semantics.hpp"
#include "oracles/explicit_belief.hpp"
#include "oracles/random_problems.hpp"

namespace py = pybind11;

namespace cpor::bindings {

void bind_testing(py::module_& core) {
  using Release = py::call_guard<py::gil_scoped_release>;
  py::module_ m = core.def_submodule("testing", "The oracles that the tests compare the planner's components with.");

  py::class_<Rng>(m, "Rng")
      .def(py::init<std::uint64_t>(), py::arg("seed"))
      .def("coin", &Rng::coin)
      .def("below", &Rng::below, py::arg("bound"));

  m.def(
      "open_run",
      [] {
        auto run = std::make_shared<Run>();
        const auto look = [run = run.get()] {
          if (PyGILState_Check() != 0) throw std::logic_error("other threads of Python have to wait");
          ++run->metrics.counts["looks"];
        };
        run->deadline = Deadline(look, Deadline::Clock::duration::zero());
        return run;
      },
      "A run for calls that let other threads of Python run: one that does not fails when it looks at the time limit. "
      "The looks are counted.");

  py::class_<RandomProblemOptions>(m, "RandomProblemOptions")
      .def(py::init<>())
      .def_readwrite("facts", &RandomProblemOptions::facts)
      .def_readwrite("hidden", &RandomProblemOptions::hidden)
      .def_readwrite("oneofs", &RandomProblemOptions::oneofs)
      .def_readwrite("disjunctions", &RandomProblemOptions::disjunctions)
      .def_readwrite("actions", &RandomProblemOptions::actions)
      .def_readwrite("sensing_actions", &RandomProblemOptions::sensing_actions)
      .def_readwrite("effects", &RandomProblemOptions::effects)
      .def_readwrite("conditional_effects", &RandomProblemOptions::conditional_effects)
      .def_readwrite("conflicting_effects", &RandomProblemOptions::conflicting_effects)
      .def_readwrite("formula_depth", &RandomProblemOptions::formula_depth);
  m.def("random_problem", &random_problem, py::arg("options"), py::arg("rng"));
  m.def(
      "random_formula", [](Problem& p, int depth, Rng& rng) { return random_formula(p.formulas, depth, rng); },
      py::arg("problem"), py::arg("depth"), py::arg("rng"), "Adds a random formula to those of the problem.");

  py::classh<ExplicitBelief, Belief>(m, "ExplicitBelief")
      .def(py::init<std::shared_ptr<Problem>, std::size_t, std::shared_ptr<Run>>(), py::arg("problem"),
           py::arg("max_worlds"), py::arg("run"), Release())
      .def_property_readonly("worlds", &ExplicitBelief::worlds);
  py::classh<CheckedBelief, Belief>(m, "CheckedBelief")
      .def(py::init<std::shared_ptr<Problem>, Belief::Ptr, Belief::Ptr>(), py::arg("problem"), py::arg("belief"),
           py::arg("oracle"));

  m.def("progress", &progress, py::arg("operator"), py::arg("state"));
  py::classh<BfsPlanner, ClassicalPlanner>(m, "BfsPlanner").def(py::init<std::size_t>(), py::arg("max_states"));
  py::classh<CheckedPlanner, ClassicalPlanner>(m, "CheckedPlanner")
      .def(py::init<std::shared_ptr<ClassicalPlanner>, std::shared_ptr<ClassicalPlanner>>(), py::arg("planner"),
           py::arg("oracle"));
}

}  // namespace cpor::bindings
