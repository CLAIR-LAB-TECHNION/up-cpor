// SPDX-License-Identifier: GPL-3.0-or-later
#include "bindings/bindings.hpp"
#include "sdr/sampler.hpp"

namespace py = pybind11;

namespace cpor::bindings {

void bind_sdr(py::module_& m) { py::classh<Sampler>(m, "Sampler"); }

}  // namespace cpor::bindings
