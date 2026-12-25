// SPDX-License-Identifier: GPL-3.0-or-later
#include <memory>
#include <utility>

#include "bindings/bindings.hpp"
#include "sdr/conjunctive_form.hpp"
#include "sdr/knowledge_translation.hpp"
#include "sdr/online_planner.hpp"
#include "sdr/planning_failure.hpp"
#include "sdr/sampler.hpp"
#include "sdr/sdr_session.hpp"

namespace py = pybind11;

namespace cpor::bindings {

namespace {

/// PlanningFailure in Python carries the outcome as an attribute.
void register_planning_failure(py::module_& m) {
  PYBIND11_CONSTINIT static py::gil_safe_call_once_and_store<py::object> type;
  type.call_once_and_store_result([&] { return py::exception<PlanningFailure>(m, "PlanningFailure"); });
  py::register_exception_translator([](std::exception_ptr error) {
    try {
      if (error) std::rethrow_exception(std::move(error));
    } catch (const PlanningFailure& failure) {
      const py::object exception = type.get_stored()(failure.what());
      exception.attr("outcome") = failure.outcome;
      PyErr_SetObject(type.get_stored().ptr(), exception.ptr());
    }
  });
}

}  // namespace

void bind_sdr(py::module_& m) {
  register_planning_failure(m);
  py::classh<Sampler>(m, "Sampler")
      .def(
          "sample",
          [](const Sampler& sampler, const Belief& belief, int size, Run& run) {
            return sampler.sample(belief, size, run.rng);
          },
          py::arg("belief"), py::arg("size"), py::arg("run"), py::call_guard<py::gil_scoped_release>());
  py::classh<RandomSampler, Sampler>(m, "RandomSampler").def(py::init<const Problem&>(), py::arg("problem"));
  py::classh<DiverseSampler, Sampler>(m, "DiverseSampler").def(py::init<const Problem&>(), py::arg("problem"));

  py::class_<ConjunctiveForm>(m, "ConjunctiveForm")
      .def(py::init<const Problem&, Deadline&>(), py::arg("problem"), py::arg("deadline"));

  py::class_<KnowledgeTranslation>(m, "KnowledgeTranslation")
      .def(py::init([](const ConjunctiveForm& problem, const std::vector<World>& worlds, Deadline& deadline) {
             if (worlds.empty()) throw py::value_error("a translation needs at least one world");
             return KnowledgeTranslation(problem, worlds, deadline);
           }),
           py::arg("problem"), py::arg("worlds"), py::arg("deadline"))
      .def_property_readonly("task", &KnowledgeTranslation::task)
      .def("actions_of", &KnowledgeTranslation::actions_of, py::arg("plan"));

  py::class_<OnlinePlanner>(m, "OnlinePlanner")
      .def(py::init<std::shared_ptr<Problem>, std::shared_ptr<ClassicalPlanner>, std::shared_ptr<Sampler>, int,
                    std::shared_ptr<Run>>(),
           py::arg("problem"), py::arg("classical_planner"), py::arg("sampler"), py::arg("sample_size"),
           py::arg("run"));

  using Release = py::call_guard<py::gil_scoped_release>;
  py::class_<SdrSession>(m, "SdrSession")
      .def(py::init<OnlinePlanner, Belief::Ptr>(), py::arg("planner"), py::arg("belief"), Release())
      .def("next_action", &SdrSession::next_action, Release())
      .def("update", &SdrSession::update, py::arg("observed"), Release())
      .def("__copy__", [](const SdrSession& session) { return session; })
      .def_property_readonly("given", &SdrSession::given)
      .def_property_readonly("belief", [](const SdrSession& session) { return session.situation().belief; });
}

}  // namespace cpor::bindings
