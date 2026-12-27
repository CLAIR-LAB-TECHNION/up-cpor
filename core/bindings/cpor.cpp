// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstddef>

#include "bindings/bindings.hpp"
#include "cpor/cpor_planner.hpp"
#include "cpor/plan_graph.hpp"

namespace py = pybind11;

namespace cpor::bindings {

void bind_cpor(py::module_& m) {
  // Python reads the nodes as numbers from a memoryview, with a row for each: the action and next. If it got an object
  // for every node and the memory ran out, the process could end.
  static_assert(sizeof(PlanGraph::Node) == 3 * sizeof(int));
  py::class_<PlanGraph> graph(m, "PlanGraph", py::buffer_protocol());
  graph
      .def_buffer([](PlanGraph& g) {
        return py::buffer_info(reinterpret_cast<int*>(g.nodes.data()), {g.nodes.size(), std::size_t{3}},
                               {sizeof(PlanGraph::Node), sizeof(int)}, /*readonly=*/true);
      })
      .def_property_readonly("nodes", [](const py::object& g) { return py::memoryview(g); })
      .def_readonly("root", &PlanGraph::root)
      .def("__len__", [](const PlanGraph& g) { return g.nodes.size(); });
  graph.attr("GOAL") = PlanGraph::kGoal;
  graph.attr("OPEN") = PlanGraph::kOpen;

  using Requirements = ClosedNodes::Requirements;
  py::class_<Requirements>(m, "Requirements")
      .def_readonly("known", &Requirements::known, kCopied)
      .def_readonly("hidden", &Requirements::hidden)
      .def_property_readonly("observations", [](const Requirements& needs) { return *needs.observations; });

  py::class_<CporPlanner>(m, "CporPlanner")
      .def(py::init<OnlinePlanner, Belief::Ptr, bool>(), py::arg("planner"), py::arg("belief").none(false),
           py::arg("reuse") = true, py::call_guard<py::gil_scoped_release>())
      .def("solve", &CporPlanner::solve, py::call_guard<py::gil_scoped_release>())
      .def_property_readonly("graph", &CporPlanner::graph)
      .def("requirements", &CporPlanner::requirements, py::arg("node"), kCopied);
}

}  // namespace cpor::bindings
