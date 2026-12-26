// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstddef>

#include "bindings/bindings.hpp"
#include "cpor/cpor_planner.hpp"
#include "cpor/plan_graph.hpp"

namespace py = pybind11;

namespace cpor::bindings {

void bind_cpor(py::module_& m) {
  py::class_<PlanGraph> graph(m, "PlanGraph");
  py::class_<PlanGraph::Node>(graph, "Node")
      .def_readonly("action", &PlanGraph::Node::action)
      .def_readonly("next", &PlanGraph::Node::next);
  graph.def_readonly("root", &PlanGraph::root)
      .def("__len__", [](const PlanGraph& g) { return g.nodes.size(); })
      .def("__getitem__", [](const PlanGraph& g, std::size_t node) { return g.nodes.at(node); });
  graph.attr("GOAL") = PlanGraph::kGoal;
  graph.attr("OPEN") = PlanGraph::kOpen;

  using Requirements = ClosedNodes::Requirements;
  py::class_<Requirements>(m, "Requirements")
      .def_readonly("known", &Requirements::known, kCopied)
      .def_readonly("hidden", &Requirements::hidden)
      .def_property_readonly("observations", [](const Requirements& needs) { return *needs.observations; });

  py::class_<CporPlanner>(m, "CporPlanner")
      .def(py::init([](OnlinePlanner planner, Belief::Ptr belief, bool continue_plan, bool reuse) {
             return CporPlanner(std::move(planner), std::move(belief), {continue_plan, reuse});
           }),
           py::arg("planner"), py::arg("belief"), py::arg("continue_plan") = false, py::arg("reuse") = true,
           py::call_guard<py::gil_scoped_release>())
      .def("solve", &CporPlanner::solve, py::call_guard<py::gil_scoped_release>())
      .def_property_readonly("graph", &CporPlanner::graph)
      .def("requirements", &CporPlanner::requirements, py::arg("node"), kCopied);
}

}  // namespace cpor::bindings
