// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstdlib>  // defines __GLIBC__
#include <memory>
#include <utility>

#ifdef __GLIBC__
#include <malloc.h>
#endif

#include "bindings/bindings.hpp"
#include "util/errors.hpp"
#include "util/run.hpp"

namespace py = pybind11;

namespace cpor::bindings {

namespace {

/// Lets Python handle pending signals, so that Ctrl-C stops a solve.
void poll_signals() {
  const py::gil_scoped_acquire gil;
  if (PyErr_CheckSignals() != 0) throw py::error_already_set();
}

/// Gives freed memory back to the system, so that it can also be used otherwise than by malloc().
void release_memory() {
#ifdef __GLIBC__
  malloc_trim(0);
#endif
}

}  // namespace

void bind_util(py::module_& m) {
  py::register_exception<Interrupted>(m, "Interrupted", PyExc_RuntimeError);
  py::register_exception<UnsupportedProblem>(m, "UnsupportedProblem", PyExc_ValueError);

  m.def("release_memory", &release_memory);

  py::enum_<TraceLevel>(m, "TraceLevel")
      .value("OFF", TraceLevel::Off)
      .value("PLANS", TraceLevel::Plans)
      .value("BRANCHES", TraceLevel::Branches)
      .value("QUERIES", TraceLevel::Queries);

  py::class_<TraceEvent>(m, "TraceEvent")
      .def_readonly("level", &TraceEvent::level, kCopied)
      .def_readonly("name", &TraceEvent::name)
      .def_property_readonly("values", [](const TraceEvent& event) {
        py::dict values;
        for (const auto& [name, value] : event.values) values[py::str(name)] = value;
        return values;
      });

  py::class_<Deadline>(m, "Deadline")
      .def("start", &Deadline::start, py::arg("seconds"))
      .def("elapsed", &Deadline::elapsed)
      .def("remaining", &Deadline::remaining)
      .def("check", &Deadline::check);

  py::class_<Run, std::shared_ptr<Run>>(m, "Run")
      .def(py::init([](std::uint64_t seed, TraceLevel level, Trace::Sink sink) {
             return std::make_shared<Run>(seed, Trace(level, std::move(sink)), Deadline(poll_signals));
           }),
           py::arg("seed") = 0, py::arg("trace_level") = TraceLevel::Off, py::arg("trace_sink") = nullptr)
      .def_property_readonly("deadline", [](Run& run) -> Deadline& { return run.deadline; })
      .def_property_readonly("counts", [](const Run& run) { return run.metrics.counts; })
      .def_property_readonly("seconds", [](const Run& run) { return run.metrics.seconds; });
}

}  // namespace cpor::bindings
