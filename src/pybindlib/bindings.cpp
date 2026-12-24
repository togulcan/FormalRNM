// SPDX-License-Identifier: MIT
// nanobind Python module entry point for FormalRNM.

#include "bindings_internal.hpp"

NB_MODULE(_formalrnm, m) {
    m.doc() = "FormalRNM: Mixed-signal SystemVerilog-RNM Bounded Model Checker (C++20 / slang / Z3)";
    m.attr("__version__") = FORMALRNM_VERSION;

    formalrnm::pybind::bindIrTypes(m);
    formalrnm::pybind::bindProverTypes(m);
    formalrnm::pybind::bindJobTypes(m);
    formalrnm::pybind::bindSessionTypes(m);
}
