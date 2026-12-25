// SPDX-License-Identifier: MIT
#include "bindings_internal.hpp"

#include "bmc.hpp"
#include "smt_exporter.hpp"

#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include <string>
#include <vector>

namespace nb = nanobind;

namespace formalrnm::pybind {

namespace {

/// Results whose property `name` refers to: a full name, or a label below some instance.
std::vector<const PropertyResult*> findResults(const CheckReport& report, const std::string& name) {
    std::vector<const PropertyResult*> all;
    for (const auto& res : report.results)
        all.push_back(&res);
    return ir::selectByPropertyName(all, name, [](const PropertyResult* r) { return r->name; });
}

} // namespace

void bindProverTypes(nb::module_& m) {
    nb::enum_<Engine>(m, "Engine")
        .value("BMC", Engine::Bmc)
        .value("KINDUCTION", Engine::KInduction)
        .value("SPACER", Engine::Spacer)
        .def("__str__", [](Engine e) { return std::string(toString(e)); });

    nb::enum_<SmtFormat>(m, "SmtFormat")
        .value("SMT2", SmtFormat::Smt2)
        .value("VMT", SmtFormat::Vmt)
        .value("CHC", SmtFormat::Chc)
        .def("__str__", [](SmtFormat f) { return std::string(toString(f)); });

    nb::enum_<CheckStatus>(m, "CheckStatus")
        .value("PASS", CheckStatus::Pass)
        .value("PROVEN", CheckStatus::Proven)
        .value("FAIL", CheckStatus::Fail)
        .value("COVERED", CheckStatus::Covered)
        .value("UNREACHABLE", CheckStatus::Unreachable)
        .value("UNKNOWN", CheckStatus::Unknown)
        .def("__str__", [](CheckStatus s) { return std::string(toString(s)); });

    nb::enum_<FloatReplay>(m, "FloatReplay")
        .value("NOT_RUN", FloatReplay::NotRun)
        .value("REPRODUCED", FloatReplay::Reproduced)
        .value("NOT_REPRODUCED", FloatReplay::NotReproduced);

    nb::class_<TraceValue>(m, "TraceValue")
        .def_static("bv", &TraceValue::bv, nb::arg("bits"))
        .def_static("real", &TraceValue::real, nb::arg("rational"), nb::arg("approx"))
        .def_static("unknown_bv", &TraceValue::unknownBV, nb::arg("width"))
        .def_static("unknown_real", &TraceValue::unknownReal)
        .def_ro("bits", &TraceValue::bits)
        .def_ro("rational", &TraceValue::rational)
        .def_ro("approx", &TraceValue::approx)
        .def_prop_ro("is_real", &TraceValue::isReal)
        .def_prop_ro("is_bv", &TraceValue::isBV)
        .def_prop_ro("is_unknown", &TraceValue::isUnknown)
        .def_prop_ro("is_irrational", &TraceValue::isIrrational)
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
        .def_ro("has_unknown_signals", &Counterexample::hasUnknownSignals)
        .def_ro("warning", &Counterexample::warning)
        .def_ro("float_replay", &Counterexample::floatReplay)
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

    nb::class_<CheckReport>(m, "CheckReport")
        .def_ro("depth", &CheckReport::depth)
        .def_ro("engine", &CheckReport::engine)
        .def_ro("results", &CheckReport::results)
        .def_ro("transition_relation_consistent", &CheckReport::transitionRelationConsistent)
        .def_ro("tr_conflict_cycle", &CheckReport::trConflictCycle)
        .def_ro("assumptions_consistent", &CheckReport::assumptionsConsistent)
        .def_ro("assume_conflict_cycle", &CheckReport::assumeConflictCycle)
        .def_ro("strict_vacuity", &CheckReport::strictVacuity)
        .def_ro("warnings", &CheckReport::warnings)
        .def_prop_ro("has_vacuous_properties", &CheckReport::hasVacuousProperties)
        .def_prop_ro("has_unknown", &CheckReport::hasUnknown)
        .def_prop_ro("all_passed", &CheckReport::allPassed)
        .def_prop_ro("all_proven", &CheckReport::allProven)
        .def("__len__", [](const CheckReport& r) { return r.results.size(); })
        .def("__getitem__",
             [](const CheckReport& r, const std::string& name) -> const PropertyResult& {
                 const auto found = findResults(r, name);
                 if (found.empty())
                     throw nb::key_error(("property not found: " + name).c_str());
                 if (found.size() > 1) {
                     std::string msg = "property name '" + name + "' is ambiguous:";
                     for (const auto* res : found)
                         msg += " " + res->name;
                     throw nb::key_error(msg.c_str());
                 }
                 return *found.front();
             },
             nb::rv_policy::reference_internal)
        .def("__contains__",
             [](const CheckReport& r, const std::string& name) {
                 return !findResults(r, name).empty();
             })
        .def("__repr__", [](const CheckReport& r) {
            return "CheckReport(depth=" + std::to_string(r.depth) + ", properties=" +
                   std::to_string(r.results.size()) +
                   ", all_passed=" + (r.allPassed() ? "True" : "False") + ")";
        });
}

} // namespace formalrnm::pybind
