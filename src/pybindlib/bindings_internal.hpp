// SPDX-License-Identifier: MIT
// Internal declarations for modular nanobind binding registration.
#pragma once

#include <nanobind/nanobind.h>

namespace formalrnm::pybind {

void bindIrTypes(nanobind::module_& m);
void bindProverTypes(nanobind::module_& m);
void bindJobTypes(nanobind::module_& m);
void bindSessionTypes(nanobind::module_& m);

} // namespace formalrnm::pybind
