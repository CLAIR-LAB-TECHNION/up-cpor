// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <pybind11/functional.h>
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

namespace cpor::bindings {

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
