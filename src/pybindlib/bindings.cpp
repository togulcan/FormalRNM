// SPDX-License-Identifier: MIT
// nanobind Python bindings for FormalRNM.

#include "bmc.hpp"
#include "frontend.hpp"
#include "ir.hpp"
#include "session.hpp"

#include <slang/ast/symbols/InstanceSymbols.h>

#include <nanobind/nanobind.h>
#include <nanobind/stl/filesystem.h>
#include <nanobind/stl/map.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include <sstream>
#include <stdexcept>
#include <string>

namespace nb = nanobind;
using namespace formalrnm;

NB_MODULE(_formalrnm, m) {
    m.doc() = "FormalRNM: Mixed-signal SystemVerilog-RNM Bounded Model Checker (C++20 / slang / Z3)";
    m.attr("__version__") = FORMALRNM_VERSION;

    // -----------------------------------------------------------------------
    // Enums
    // -----------------------------------------------------------------------
    nb::enum_<Engine>(m, "Engine")
        .value("BMC", Engine::Bmc)
        .value("KINDUCTION", Engine::KInduction)
        .def("__str__", [](Engine e) { return std::string(toString(e)); });

    nb::enum_<CheckStatus>(m, "CheckStatus")
        .value("PASS", CheckStatus::Pass)
        .value("PROVEN", CheckStatus::Proven)
        .value("FAIL", CheckStatus::Fail)
        .value("UNKNOWN", CheckStatus::Unknown)
        .def("__str__", [](CheckStatus s) { return std::string(toString(s)); });

    nb::enum_<Session::State>(m, "SessionState")
        .value("EMPTY", Session::State::Empty)
        .value("ELABORATED", Session::State::Elaborated)
        .value("LOWERED", Session::State::Lowered)
        .value("PROVED", Session::State::Proved);

    nb::enum_<ir::SignalKind>(m, "SignalKind")
        .value("INPUT", ir::SignalKind::Input)
        .value("STATE", ir::SignalKind::State)
        .value("WIRE", ir::SignalKind::Wire)
        .def("__str__", [](ir::SignalKind k) { return std::string(ir::toString(k)); });

    // -----------------------------------------------------------------------
    // IR inspection types
    // -----------------------------------------------------------------------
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

    // -----------------------------------------------------------------------
    // BMC results & counterexamples
    // -----------------------------------------------------------------------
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
        .def_ro("name", &PropertyResult::name)
        .def_ro("location", &PropertyResult::location)
        .def_ro("status", &PropertyResult::status)
        .def_ro("cex", &PropertyResult::cex)
        .def_ro("induction_k", &PropertyResult::inductionK)
        .def_ro("detail", &PropertyResult::detail)
        .def_prop_ro("passed", &PropertyResult::passed)
        .def_prop_ro("proven", &PropertyResult::proven)
        .def("__repr__", [](const PropertyResult& r) {
            return "PropertyResult(" + r.name + ": " + toString(r.status) + ")";
        });

    nb::class_<BmcReport>(m, "BmcReport")
        .def_ro("depth", &BmcReport::depth)
        .def_ro("engine", &BmcReport::engine)
        .def_ro("results", &BmcReport::results)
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

    // -----------------------------------------------------------------------
    // JobConfig & TOML loaders
    // -----------------------------------------------------------------------
    nb::class_<JobConfig>(m, "JobConfig")
        .def(nb::init<>())
        .def_prop_rw(
            "files",
            [](const JobConfig& j) { return j.frontend.files; },
            [](JobConfig& j, std::vector<std::string> v) { j.frontend.files = std::move(v); })
        .def_prop_rw(
            "top",
            [](const JobConfig& j) { return j.frontend.top; },
            [](JobConfig& j, std::optional<std::string> v) { j.frontend.top = std::move(v); })
        .def_prop_rw(
            "defines",
            [](const JobConfig& j) { return j.frontend.defines; },
            [](JobConfig& j, std::vector<std::string> v) { j.frontend.defines = std::move(v); })
        .def_prop_rw(
            "include_dirs",
            [](const JobConfig& j) { return j.frontend.includeDirs; },
            [](JobConfig& j, std::vector<std::string> v) { j.frontend.includeDirs = std::move(v); })
        .def_prop_rw(
            "params",
            [](const JobConfig& j) { return j.frontend.params; },
            [](JobConfig& j, std::map<std::string, std::string> p) {
                j.frontend.params = std::move(p);
            })
        .def_prop_rw(
            "depth",
            [](const JobConfig& j) { return j.bmc.depth; },
            [](JobConfig& j, uint32_t d) { j.bmc.depth = d; })
        .def_prop_rw(
            "engine",
            [](const JobConfig& j) { return j.bmc.engine; },
            [](JobConfig& j, Engine e) { j.bmc.engine = e; })
        .def_prop_rw(
            "enable_coi",
            [](const JobConfig& j) { return j.bmc.enableCoi; },
            [](JobConfig& j, bool c) { j.bmc.enableCoi = c; })
        .def_prop_rw(
            "property",
            [](const JobConfig& j) { return j.bmc.property; },
            [](JobConfig& j, std::optional<std::string> p) { j.bmc.property = std::move(p); })
        .def_prop_rw(
            "show_monitors",
            [](const JobConfig& j) { return j.bmc.showMonitors; },
            [](JobConfig& j, bool s) { j.bmc.showMonitors = s; })
        .def_rw("vcd_path", &JobConfig::vcdPath)
        .def_rw("dump_ir", &JobConfig::dumpIr);

    m.def("load_job", &loadJobFile, nb::arg("path"),
          "Load a declarative TOML job configuration file.");
    m.def("parse_job_toml",
          [](const std::string& text, const std::string& baseDir) {
              return parseJobToml(text, baseDir.empty() ? std::filesystem::path{}
                                                        : std::filesystem::path(baseDir));
          },
          nb::arg("text"), nb::arg("base_dir") = "",
          "Parse a declarative TOML job configuration from a string.");

    // -----------------------------------------------------------------------
    // Stateful Session
    // -----------------------------------------------------------------------
    nb::class_<Session>(m, "Session")
        .def(nb::init<>())
        // Stage 1: Read & frontend configuration
        .def("read", &Session::read, nb::arg("file"), nb::rv_policy::reference_internal)
        .def("read_files", &Session::readFiles, nb::arg("files"), nb::rv_policy::reference_internal)
        .def("add_define", &Session::addDefine, nb::arg("define"),
             nb::rv_policy::reference_internal)
        .def("add_include_dir", &Session::addIncludeDir, nb::arg("dir"),
             nb::rv_policy::reference_internal)
        .def("set_param",
             [](Session& s, const std::string& name, nb::object value) -> Session& {
                 return s.setParam(name, nb::cast<std::string>(nb::str(value)));
             },
             nb::arg("name"), nb::arg("value"), nb::rv_policy::reference_internal)
        .def("clear_params", &Session::clearParams, nb::rv_policy::reference_internal)
        .def("set_top", &Session::setTop, nb::arg("top_module"), nb::rv_policy::reference_internal)
        .def("clear_top", &Session::clearTop, nb::rv_policy::reference_internal)
        .def("apply_job", &Session::applyJob, nb::arg("job"), nb::rv_policy::reference_internal)
        // Stage 2: Elaborate
        .def("elaborate", &Session::elaborate,
             "Elaborate staged SystemVerilog sources with -DFORMAL.")
        // Stage 3: Lower & BMC configuration
        .def("lower",
             [](Session& s) {
                 const auto& ts = s.lower();
                 return ts.signals;
             },
             "Lower elaborated AST into IR and return the signal table.")
        .def("set_depth", &Session::setDepth, nb::arg("depth"), nb::rv_policy::reference_internal)
        .def("set_engine", &Session::setEngine, nb::arg("engine"),
             nb::rv_policy::reference_internal)
        .def("set_coi", &Session::setEnableCoi, nb::arg("enable"),
             nb::rv_policy::reference_internal)
        .def("select_property", &Session::selectProperty, nb::arg("property_name"),
             nb::rv_policy::reference_internal)
        .def("clear_property_selection", &Session::clearPropertySelection,
             nb::rv_policy::reference_internal)
        .def("set_show_monitors", &Session::setShowMonitors, nb::arg("show"),
             nb::rv_policy::reference_internal)
        // Stage 4: Prove & trace helpers
        .def("prove", &Session::prove, nb::rv_policy::reference_internal,
             "Run Z3 Bounded Model Checking on the lowered design.")
        .def("write_vcd", &Session::writeVcd, nb::arg("path"), nb::arg("property") = std::nullopt,
             "Write counterexample trace to a VCD file.")
        .def("format_trace",
             [](const Session& s, const Counterexample& cex, std::optional<bool> includeMonitors) {
                 const auto* ts = s.transitionSystem();
                 if (!ts)
                     throw std::logic_error("session has not been lowered yet");
                 return formatTrace(*ts, cex,
                                    includeMonitors.value_or(s.bmcOptions().showMonitors));
             },
             nb::arg("cex"), nb::arg("include_monitors") = std::nullopt)
        .def("dump_ir",
             [](const Session& s) {
                 const auto* ts = s.transitionSystem();
                 if (!ts)
                     throw std::logic_error("session has not been lowered yet");
                 return ir::dump(*ts);
             })
        .def("signals",
             [](const Session& s) -> std::vector<ir::Signal> {
                 const auto* ts = s.transitionSystem();
                 if (!ts)
                     return {};
                 return ts->signals;
             })
        .def("signal_names",
             [](const Session& s, std::optional<bool> includeMonitors) {
                 const auto* ts = s.transitionSystem();
                 std::vector<std::string> names;
                 if (!ts)
                     return names;
                 bool showMon = includeMonitors.value_or(s.bmcOptions().showMonitors);
                 for (const auto& sig : ts->signals) {
                     if (!showMon && sig.isMonitor)
                         continue;
                     names.push_back(sig.name);
                 }
                 return names;
             },
             nb::arg("include_monitors") = std::nullopt)
        .def("reset", &Session::reset)
        // Inspection properties
        .def_prop_ro("state", &Session::state)
        .def_prop_ro("diagnostics", &Session::lastDiagnostics)
        .def_prop_ro("top_module",
                     [](const Session& s) -> std::optional<std::string> {
                         if (!s.design())
                             return std::nullopt;
                         return std::string(s.design()->top().name);
                     })
        .def_prop_ro("files", [](const Session& s) { return s.frontendOptions().files; })
        .def_prop_ro("defines", [](const Session& s) { return s.frontendOptions().defines; })
        .def_prop_ro("include_dirs",
                     [](const Session& s) { return s.frontendOptions().includeDirs; })
        .def_prop_ro("params", [](const Session& s) { return s.frontendOptions().params; })
        .def_prop_ro("depth", [](const Session& s) { return s.bmcOptions().depth; })
        .def_prop_ro("engine", [](const Session& s) { return s.bmcOptions().engine; })
        .def_prop_ro("enable_coi", [](const Session& s) { return s.bmcOptions().enableCoi; })
        .def_prop_ro("selected_property", [](const Session& s) { return s.bmcOptions().property; })
        .def_prop_ro("show_monitors", [](const Session& s) { return s.bmcOptions().showMonitors; })
        .def_prop_ro("last_report",
                     [](const Session& s) -> const BmcReport* { return s.lastReport(); },
                     nb::rv_policy::reference_internal);
}
