// SPDX-License-Identifier: GPL-3.0-or-later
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
  graph.def_readonly("nodes", &PlanGraph::nodes).def_readonly("root", &PlanGraph::root);
  graph.attr("GOAL") = PlanGraph::kGoal;
  graph.attr("OPEN") = PlanGraph::kOpen;

  py::class_<CporPlanner>(m, "CporPlanner")
      .def(py::init([](OnlinePlanner planner, Belief::Ptr belief, bool continue_plan, bool reuse) {
             return CporPlanner(std::move(planner), std::move(belief), {continue_plan, reuse});
           }),
           py::arg("planner"), py::arg("belief"), py::arg("continue_plan") = false, py::arg("reuse") = true,
           py::call_guard<py::gil_scoped_release>())
      .def("solve", &CporPlanner::solve, py::call_guard<py::gil_scoped_release>())
      .def_property_readonly("graph", &CporPlanner::graph);
}

}  // namespace cpor::bindings
