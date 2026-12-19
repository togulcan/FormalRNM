// SPDX-License-Identifier: MIT
#include "bindings_internal.hpp"

#include "ir.hpp"

#include <nanobind/stl/string.h>

#include <string>

namespace nb = nanobind;

namespace formalrnm::pybind {

void bindIrTypes(nb::module_& m) {
    nb::enum_<ir::SignalKind>(m, "SignalKind")
        .value("INPUT", ir::SignalKind::Input)
        .value("STATE", ir::SignalKind::State)
        .value("WIRE", ir::SignalKind::Wire)
        .def("__str__", [](ir::SignalKind k) { return std::string(ir::toString(k)); });

    nb::enum_<ir::Property::Kind>(m, "PropertyKind")
        .value("ASSERT", ir::Property::Kind::Assert)
        .value("ASSUME", ir::Property::Kind::Assume)
        .value("COVER", ir::Property::Kind::Cover)
        .def("__str__", [](ir::Property::Kind k) { return std::string(ir::toString(k)); });

    nb::class_<ir::Sort>(m, "Sort")
        .def_ro("width", &ir::Sort::width)
        .def_ro("is_signed", &ir::Sort::isSigned)
        .def_prop_ro("is_real", &ir::Sort::isReal)
        .def_prop_ro("is_bv", &ir::Sort::isBV)
        .def("__str__", &ir::Sort::str)
        .def("__repr__", [](const ir::Sort& s) { return "Sort(" + s.str() + ")"; });

    nb::class_<ir::Signal>(m, "Signal")
        .def_ro("name", &ir::Signal::name)
        .def_ro("sort", &ir::Signal::sort)
        .def_ro("kind", &ir::Signal::kind)
        .def_ro("location", &ir::Signal::location)
        .def_ro("is_top_port", &ir::Signal::isTopPort)
        .def_ro("is_monitor", &ir::Signal::isMonitor)
        .def("__repr__", [](const ir::Signal& s) {
            return "Signal(" + std::string(ir::toString(s.kind)) + " " + s.sort.str() + " " +
                   s.name + ")";
        });
}

} // namespace formalrnm::pybind
