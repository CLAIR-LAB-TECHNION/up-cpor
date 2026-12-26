// SPDX-License-Identifier: GPL-3.0-or-later
#include "bindings/bindings.hpp"
#include "classical/classical_planner.hpp"
#include "classical/ff_process_planner.hpp"

namespace py = pybind11;

namespace cpor::bindings {

namespace {

/// Lets Python classes implement ClassicalPlanner. They may keep what they get: Python gets copies, except of an object
/// that it already has.
class PyClassicalPlanner : public ClassicalPlanner, public py::trampoline_self_life_support {
 public:
  ClassicalResult solve(const ClassicalTask& task, Deadline& deadline) override {
    PYBIND11_OVERRIDE_PURE(ClassicalResult, ClassicalPlanner, solve, task, deadline);
  }
};

}  // namespace

void bind_classical(py::module_& m) {
  py::class_<ClassicalTask> task(m, "ClassicalTask");
  py::class_<ClassicalTask::Effect>(task, "Effect")
      .def(py::init<std::vector<int>, std::vector<int>, std::vector<int>>(), py::arg("condition"), py::arg("add"),
           py::arg("delete"))
      .def_readonly("condition", &ClassicalTask::Effect::condition)
      .def_readonly("add", &ClassicalTask::Effect::add)
      .def_readonly("delete", &ClassicalTask::Effect::del);
  py::class_<ClassicalTask::Operator>(task, "Operator")
      .def(py::init<std::vector<int>, std::vector<ClassicalTask::Effect>>(), py::arg("precondition"),
           py::arg("effects"))
      .def_readonly("precondition", &ClassicalTask::Operator::precondition)
      .def_readonly("effects", &ClassicalTask::Operator::effects, kCopied);
  task.def(py::init<int, std::vector<int>, std::vector<int>, std::vector<ClassicalTask::Operator>>(), py::arg("facts"),
           py::arg("initial"), py::arg("goal"), py::arg("operators"))
      .def_readonly("facts", &ClassicalTask::facts)
      .def_readonly("initial", &ClassicalTask::initial)
      .def_readonly("goal", &ClassicalTask::goal)
      .def_readonly("operators", &ClassicalTask::operators, kCopied);

  py::class_<ClassicalResult> result(m, "ClassicalResult");
  py::enum_<ClassicalResult::Outcome>(result, "Outcome")
      .value("PLAN", ClassicalResult::Outcome::Plan)
      .value("EXHAUSTED", ClassicalResult::Outcome::Exhausted)
      .value("UNSUPPORTED", ClassicalResult::Outcome::Unsupported)
      .value("CUT_OFF", ClassicalResult::Outcome::CutOff)
      .value("OUT_OF_MEMORY", ClassicalResult::Outcome::OutOfMemory)
      .value("INTERRUPTED", ClassicalResult::Outcome::Interrupted)
      .value("INTERNAL_ERROR", ClassicalResult::Outcome::InternalError);
  result
      .def(py::init<ClassicalResult::Outcome, std::vector<int>, std::string>(), py::arg("outcome"),
           py::arg("plan") = std::vector<int>{}, py::arg("reason") = "")
      .def_readonly("outcome", &ClassicalResult::outcome, kCopied)
      .def_readonly("plan", &ClassicalResult::plan)
      .def_readonly("reason", &ClassicalResult::reason);

  py::classh<ClassicalPlanner, PyClassicalPlanner>(m, "ClassicalPlanner")
      .def(py::init<>())
      .def("solve", &ClassicalPlanner::solve, py::arg("task"), py::arg("deadline"),
           py::call_guard<py::gil_scoped_release>());
  py::classh<FfProcessPlanner, ClassicalPlanner>(m, "FfProcessPlanner")
      .def(py::init<std::string>(), py::arg("helper_path"));
}

}  // namespace cpor::bindings
