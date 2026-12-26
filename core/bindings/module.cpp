// SPDX-License-Identifier: GPL-3.0-or-later
#include "bindings/bindings.hpp"

PYBIND11_MODULE(_core, m) {
  using namespace cpor::bindings;
  m.doc() =
      "The native core of up-cpor. An argument that does not fit raises an exception.\n"
      "Objects of different problems are not told apart: together they may also give an answer without a meaning.";
  bind_util(m);
  bind_model(m);
  bind_belief(m);
  bind_classical(m);
  bind_sdr(m);
  bind_cpor(m);
#ifdef UP_CPOR_TEST_COMPONENTS
  bind_testing(m);
#endif
}
