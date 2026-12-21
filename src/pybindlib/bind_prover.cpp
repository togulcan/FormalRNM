// SPDX-License-Identifier: MIT
#include "bindings_internal.hpp"

#include "bmc.hpp"

#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include <string>

namespace nb = nanobind;

namespace formalrnm::pybind {

void bindProverTypes(nb::module_& m) {
    nb::enum_<Engine>(m, "Engine")
        .value("BMC", Engine::Bmc)
        .value("KINDUCTION", Engine::KInduction)
        .def("__str__", [](Engine e) { return std::string(toString(e)); });

    nb::enum_<CheckStatus>(m, "CheckStatus")
        .value("PASS", CheckStatus::Pass)
        .value("PROVEN", CheckStatus::Proven)
        .value("FAIL", CheckStatus::Fail)
        .value("COVERED", CheckStatus::Covered)
        .value("UNREACHABLE", CheckStatus::Unreachable)
        .value("UNKNOWN", CheckStatus::Unknown)
        .def("__str__", [](CheckStatus s) { return std::string(toString(s)); });

    nb::class_<TraceValue>(m, "TraceValue")
        .def_static("bv", &TraceValue::bv, nb::arg("bits"))
        .def_static("real", &TraceValue::real, nb::arg("rational"), nb::arg("approx"))
        .def_ro("bits", &TraceValue::bits)
        .def_ro("rational", &TraceValue::rational)
        .def_ro("approx", &TraceValue::approx)
        .def_prop_ro("is_real", &TraceValue::isReal)
        .def_prop_ro("is_bv", &TraceValue::isBV)
        .def("as_uint", &TraceValue::asUint64)
        .def("__str__", &TraceValue::str)
        .def("__repr__", [](const TraceValue& v) { return "TraceValue(" + v.str() + ")"; });

    nb::class_<TraceCycle>(m, "TraceCycle")
        .def(nb::init<>())
        .def(nb::init<uint32_t, std::vector<TraceValue>>(), nb::arg("cycle"), nb::arg("values"))
        .def_rw("cycle", &TraceCycle::cycle)
        .def_rw("values", &TraceCycle::values)
        .def("__repr__", [](const TraceCycle& c) {
            return "TraceCycle(cycle=" + std::to_string(c.cycle) + ", signals=" +
                   std::to_string(c.values.size()) + ")";
        });

    nb::class_<Counterexample>(m, "Counterexample")
        .def(nb::init<>())
        .def(nb::init<uint32_t, std::vector<TraceCycle>>(), nb::arg("fail_cycle"),
             nb::arg("cycles"))
        .def_rw("fail_cycle", &Counterexample::failCycle)
        .def_rw("cycles", &Counterexample::cycles)
        .def("__len__", [](const Counterexample& c) { return c.cycles.size(); })
        .def("__repr__", [](const Counterexample& c) {
            return "Counterexample(fail_cycle=" + std::to_string(c.failCycle) + ", len=" +
                   std::to_string(c.cycles.size()) + ")";
        });

    nb::class_<PropertyResult>(m, "PropertyResult")
        .def_ro("kind", &PropertyResult::kind)
        .def_ro("name", &PropertyResult::name)
        .def_ro("location", &PropertyResult::location)
        .def_ro("status", &PropertyResult::status)
        .def_ro("cex", &PropertyResult::cex)
        .def_ro("induction_k", &PropertyResult::inductionK)
        .def_ro("vacuous", &PropertyResult::vacuous)
        .def_ro("vacuity_unknown", &PropertyResult::vacuityUnknown)
        .def_ro("detail", &PropertyResult::detail)
        .def_prop_ro("is_cover", &PropertyResult::isCover)
        .def_prop_ro("covered", &PropertyResult::covered)
        .def_prop_ro("passed", &PropertyResult::passed)
        .def_prop_ro("proven", &PropertyResult::proven)
        .def("__repr__", [](const PropertyResult& r) {
            return "PropertyResult(" + r.name + ": " + toString(r.status) + ")";
        });

    nb::class_<PropertyVacuity>(m, "PropertyVacuity")
        .def_ro("name", &PropertyVacuity::name)
        .def_ro("location", &PropertyVacuity::location)
        .def_ro("triggered", &PropertyVacuity::triggered)
        .def_ro("trigger_unknown", &PropertyVacuity::triggerUnknown)
        .def_ro("first_trigger_cycle", &PropertyVacuity::firstTriggerCycle)
        .def_ro("witness", &PropertyVacuity::witness)
        .def_ro("detail", &PropertyVacuity::detail);

    nb::class_<VacuityReport>(m, "VacuityReport")
        .def_ro("depth", &VacuityReport::depth)
        .def_ro("transition_relation_consistent", &VacuityReport::transitionRelationConsistent)
        .def_ro("tr_conflict_cycle", &VacuityReport::trConflictCycle)
        .def_ro("assumptions_consistent", &VacuityReport::assumptionsConsistent)
        .def_ro("assume_conflict_cycle", &VacuityReport::assumeConflictCycle)
        .def_ro("properties", &VacuityReport::properties)
        .def_ro("warnings", &VacuityReport::warnings)
        .def_prop_ro("has_vacuous_properties", &VacuityReport::hasVacuousProperties)
        .def_prop_ro("has_unknown_vacuity", &VacuityReport::hasUnknownVacuity)
        .def_prop_ro("ok", &VacuityReport::ok);

    nb::class_<BmcReport>(m, "BmcReport")
        .def_ro("depth", &BmcReport::depth)
        .def_ro("engine", &BmcReport::engine)
        .def_ro("results", &BmcReport::results)
        .def_ro("transition_relation_consistent", &BmcReport::transitionRelationConsistent)
        .def_ro("tr_conflict_cycle", &BmcReport::trConflictCycle)
        .def_ro("assumptions_consistent", &BmcReport::assumptionsConsistent)
        .def_ro("assume_conflict_cycle", &BmcReport::assumeConflictCycle)
        .def_ro("strict_vacuity", &BmcReport::strictVacuity)
        .def_ro("warnings", &BmcReport::warnings)
        .def_prop_ro("has_vacuous_properties", &BmcReport::hasVacuousProperties)
        .def_prop_ro("all_passed", &BmcReport::allPassed)
        .def_prop_ro("all_proven", &BmcReport::allProven)
        .def("__len__", [](const BmcReport& r) { return r.results.size(); })
        .def("__getitem__",
             [](const BmcReport& r, const std::string& name) -> const PropertyResult& {
                 for (const auto& res : r.results) {
                     if (res.name == name)
                         return res;
                 }
                 throw nb::key_error(("property not found: " + name).c_str());
             },
             nb::rv_policy::reference_internal)
        .def("__contains__",
             [](const BmcReport& r, const std::string& name) {
                 for (const auto& res : r.results) {
                     if (res.name == name)
                         return true;
                 }
                 return false;
             })
        .def("__repr__", [](const BmcReport& r) {
            return "BmcReport(depth=" + std::to_string(r.depth) + ", properties=" +
                   std::to_string(r.results.size()) +
                   ", all_passed=" + (r.allPassed() ? "True" : "False") + ")";
        });
}

} // namespace formalrnm::pybind
