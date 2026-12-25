// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <pybind11/functional.h>
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

namespace cpor::bindings {

/// The policy for members of class types: Python gets a copy. A reference would have to keep its owner alive, and if
/// the memory runs out while the two are tied together, the process ends instead of raising MemoryError.
constexpr pybind11::return_value_policy kCopied = pybind11::return_value_policy::copy;

void bind_util(pybind11::module_& m);
void bind_model(pybind11::module_& m);
void bind_belief(pybind11::module_& m);
void bind_classical(pybind11::module_& m);
void bind_sdr(pybind11::module_& m);
void bind_cpor(pybind11::module_& m);
#ifdef UP_CPOR_TEST_COMPONENTS
void bind_testing(pybind11::module_& core);
#endif

}  // namespace cpor::bindings
