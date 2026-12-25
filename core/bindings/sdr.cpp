// SPDX-License-Identifier: GPL-3.0-or-later
#include "bindings/bindings.hpp"
#include "sdr/conjunctive_form.hpp"
#include "sdr/knowledge_translation.hpp"
#include "sdr/sampler.hpp"

namespace py = pybind11;

namespace cpor::bindings {

void bind_sdr(py::module_& m) {
  py::classh<Sampler>(m, "Sampler");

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
}

}  // namespace cpor::bindings
