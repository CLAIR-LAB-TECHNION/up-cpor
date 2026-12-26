// SPDX-License-Identifier: GPL-3.0-or-later
#include "belief/belief.hpp"

#include "belief/regression_belief.hpp"
#include "bindings/bindings.hpp"

namespace py = pybind11;

namespace cpor::bindings {

namespace {

/// Lets Python classes implement Belief.
class PyBelief : public Belief, public py::trampoline_self_life_support {
 public:
  using MaybeWorld = std::optional<World>;

  bool consistent() const override { PYBIND11_OVERRIDE_PURE(bool, Belief, consistent, ); }
  bool entails(Formula f, const std::vector<Literal>& assuming) const override {
    PYBIND11_OVERRIDE_PURE(bool, Belief, entails, f, assuming);
  }
  LiteralSet known() const override { PYBIND11_OVERRIDE_PURE(LiteralSet, Belief, known, ); }
  Ptr apply(int action) const override { PYBIND11_OVERRIDE_PURE(Ptr, Belief, apply, action); }
  Ptr observe(Literal literal) const override { PYBIND11_OVERRIDE_PURE(Ptr, Belief, observe, literal); }
  std::optional<World> world(const std::vector<Literal>& preferences,
                             const std::vector<State>& excluding) const override {
    PYBIND11_OVERRIDE_PURE(MaybeWorld, Belief, world, preferences, excluding);
  }
  std::optional<World> witness(Formula f) const override { PYBIND11_OVERRIDE_PURE(MaybeWorld, Belief, witness, f); }
};

}  // namespace

void bind_belief(py::module_& m) {
  using Release = py::call_guard<py::gil_scoped_release>;
  py::classh<Belief, PyBelief>(m, "Belief")
      .def(py::init<>())
      .def("consistent", &Belief::consistent, Release())
      .def("entails", &Belief::entails, py::arg("formula"), py::arg("assuming") = std::vector<Literal>{}, Release())
      .def("known", &Belief::known, Release())
      .def("apply", &Belief::apply, py::arg("action"), Release())
      .def("observe", &Belief::observe, py::arg("literal"), Release())
      .def("world", &Belief::world, py::arg("preferences"), py::arg("excluding") = std::vector<State>{}, Release())
      .def("witness", &Belief::witness, py::arg("formula"), Release());
  py::classh<RegressionBelief, Belief>(m, "RegressionBelief")
      .def(py::init<std::shared_ptr<const Problem>, std::shared_ptr<Run>>(), py::arg("problem").none(false),
           py::arg("run").none(false), Release());
}

}  // namespace cpor::bindings
