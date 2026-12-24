// SPDX-License-Identifier: MIT
#include "bindings_internal.hpp"
#include "config_properties.hpp"

#include "session.hpp"

#include <slang/ast/symbols/InstanceSymbols.h>

#include <nanobind/stl/filesystem.h>
#include <nanobind/stl/map.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace nb = nanobind;

namespace formalrnm::pybind {

namespace {

using SessionClass = nb::class_<Session>;

const ir::TransitionSystem& converted(const Session& s) {
    if (const auto* ts = s.transitionSystem())
        return *ts;
    throw std::logic_error("session has not been converted yet");
}

bool showsMonitors(const Session& s, std::optional<bool> requested) {
    return requested.value_or(s.checkOptions().showMonitors);
}

/// The configured options of `s` with the arguments of `export_smt` and `write_smt`.
SmtExportOptions exportOptions(const Session& s, SmtFormat format,
                               std::optional<std::string> property, std::optional<uint32_t> depth,
                               std::optional<bool> enableCoi, std::string logic, bool getModel) {
    SmtExportOptions options = s.exportOptions();
    options.format = format;
    options.depth = depth.value_or(options.depth);
    options.enableCoi = enableCoi.value_or(options.enableCoi);
    if (property)
        options.property = std::move(property);
    options.logic = std::move(logic);
    options.includeGetModel = getModel;
    return options;
}

void bindDesign(SessionClass& session) {
    session.def("read", &Session::read, nb::arg("file"), nb::rv_policy::reference_internal)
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
        .def("set_reset", &Session::setReset, nb::arg("signal"), nb::arg("active_low") = true,
             nb::rv_policy::reference_internal,
             "Configure explicit reset signal used for cycle-0 State::init extraction.")
        .def("clear_reset", &Session::clearReset, nb::rv_policy::reference_internal,
             "Restore default structural async-reset auto-inference.")
        .def("disable_reset", &Session::disableReset, nb::rv_policy::reference_internal,
             "Disable all reset-branch init extraction (all registers start unconstrained).")
        .def("set_auto_async_reset", &Session::setAutoAsyncReset, nb::arg("enable"),
             nb::rv_policy::reference_internal,
             "Enable or disable structural async-reset auto-inference.")
        .def("apply_job", &Session::applyJob, nb::arg("job"), nb::rv_policy::reference_internal);
    session.def("elaborate", &Session::elaborate,
             "Elaborate staged SystemVerilog sources with -DFORMAL.")
        .def("convert",
             [](Session& s) {
                 const auto& ts = s.convert();
                 return ts.signals;
             },
             "Convert elaborated AST into IR and return the signal table.");
}

void bindOptions(SessionClass& session) {
    session.def("set_depth", &Session::setDepth, nb::arg("depth"), nb::rv_policy::reference_internal)
        .def("set_engine", &Session::setEngine, nb::arg("engine"),
             nb::rv_policy::reference_internal)
        .def("set_coi", &Session::setEnableCoi, nb::arg("enable"),
             nb::rv_policy::reference_internal)
        .def("set_vacuity", &Session::setCheckVacuity, nb::arg("enable"),
             nb::rv_policy::reference_internal)
        .def("set_strict_vacuity", &Session::setStrictVacuity, nb::arg("enable"),
             nb::rv_policy::reference_internal)
        .def("set_simple_path", &Session::setSimplePath, nb::arg("enable"),
             nb::rv_policy::reference_internal)
        .def("set_timeout", &Session::setTimeoutMs, nb::arg("timeout_ms"),
             nb::rv_policy::reference_internal)
        .def("set_rlimit", &Session::setRlimit, nb::arg("rlimit"),
             nb::rv_policy::reference_internal)
        .def("set_jobs", &Session::setJobs, nb::arg("jobs"), nb::rv_policy::reference_internal)
        .def("set_multiclock", &Session::setMultiClock, nb::arg("enable"),
             nb::rv_policy::reference_internal)
        .def("set_max_loop_iterations", &Session::setMaxLoopIterations, nb::arg("limit"),
             nb::rv_policy::reference_internal)
        .def("set_max_inline_depth", &Session::setMaxInlineDepth, nb::arg("depth"),
             nb::rv_policy::reference_internal)
        .def("set_option",
             [](Session& s, const std::string& name, nb::object value) -> Session& {
                 return s.setOption(name, nb::cast<std::string>(nb::str(value)));
             },
             nb::arg("name"), nb::arg("value"), nb::rv_policy::reference_internal)
        .def("get_option",
             [](const Session& s, const std::string& name) { return s.getOption(name); },
             nb::arg("name"))
        .def_static("option_names",
                    []() {
                        std::vector<std::string> names;
                        for (const auto& spec : optionSpecs())
                            names.emplace_back(spec.name);
                        return names;
                    })
        .def("select_property", &Session::selectProperty, nb::arg("property_name"),
             nb::rv_policy::reference_internal)
        .def("clear_property_selection", &Session::clearPropertySelection,
             nb::rv_policy::reference_internal)
        .def("set_show_monitors", &Session::setShowMonitors, nb::arg("show"),
             nb::rv_policy::reference_internal);
}

void bindChecks(SessionClass& session) {
    session.def("prove", &Session::prove, nb::rv_policy::reference_internal,
             "Run Z3 formal verification on the converted design.")
        .def("check_assumptions",
             [](Session& s) {
                 const auto outcome = s.checkAssumptions();
                 if (!outcome.conflictCycle && outcome.unknownCycle &&
                     PyErr_WarnEx(PyExc_RuntimeWarning,
                                  "the solver gave up before it could decide the assumptions",
                                  1) < 0)
                     throw nb::python_error();
                 return outcome.conflictCycle;
             },
             "Check whether assumptions remain jointly satisfiable up to depth.")
        .def("check_vacuity", &Session::checkVacuity,
             "Check assumption consistency and assertion trigger reachability.")
        .def("write_vcd", &Session::writeVcd, nb::arg("path"), nb::arg("property") = std::nullopt,
             "Write counterexample trace to a VCD file.");
}

void bindExport(SessionClass& session) {
    session.def("export_smt",
             [](Session& s, SmtFormat format, std::optional<std::string> property,
                std::optional<uint32_t> depth, std::optional<bool> enableCoi, std::string logic,
                bool getModel) {
                 return s.exportSmt(exportOptions(s, format, std::move(property), depth, enableCoi,
                                                  std::move(logic), getModel));
             },
             nb::arg("format") = SmtFormat::Smt2, nb::arg("property") = std::nullopt,
             nb::arg("depth") = std::nullopt, nb::arg("enable_coi") = std::nullopt,
             nb::arg("logic") = "", nb::arg("get_model") = false,
             "Export the converted design to SMT-LIB2, VMT, or CHC-SMT2 text.")
        .def("write_smt",
             [](Session& s, const std::string& path, SmtFormat format,
                std::optional<std::string> property, std::optional<uint32_t> depth,
                std::optional<bool> enableCoi, std::string logic, bool getModel) {
                 s.writeSmt(path, exportOptions(s, format, std::move(property), depth, enableCoi,
                                                std::move(logic), getModel));
             },
             nb::arg("path"), nb::arg("format") = SmtFormat::Smt2,
             nb::arg("property") = std::nullopt, nb::arg("depth") = std::nullopt,
             nb::arg("enable_coi") = std::nullopt, nb::arg("logic") = "",
             nb::arg("get_model") = false,
             "Write the converted design to an SMT-LIB2, VMT, or CHC-SMT2 file.");
}

void bindInspection(SessionClass& session) {
    session.def("format_trace",
             [](const Session& s, const Counterexample& cex, std::optional<bool> includeMonitors) {
                 return ReportFormatter(converted(s), showsMonitors(s, includeMonitors))
                     .formatTrace(cex);
             },
             nb::arg("cex"), nb::arg("include_monitors") = std::nullopt)
        .def("dump_ir",
             [](const Session& s) { return ir::dump(converted(s)); })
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
                 const bool showMon = showsMonitors(s, includeMonitors);
                 for (const auto& sig : ts->signals) {
                     if (!showMon && sig.isMonitor)
                         continue;
                     names.push_back(sig.name);
                 }
                 return names;
             },
             nb::arg("include_monitors") = std::nullopt)
        .def("reset", &Session::reset)
        .def_prop_ro("state", &Session::state)
        .def_prop_ro("diagnostics", &Session::lastDiagnostics)
        .def_prop_ro("top_module",
                     [](const Session& s) -> std::optional<std::string> {
                         if (!s.design())
                             return std::nullopt;
                         return std::string(s.design()->top().name);
                     });

    const auto define = [&](const char* name, auto section, auto member) {
        session.def_prop_ro(name, [section, member](const Session& s) {
            return s.config().*section.*member;
        });
    };
    forEachConfigProperty(define);
    define("check_vacuity_enabled", &JobConfig::check, &CheckOptions::checkVacuity);
    define("selected_property", &JobConfig::check, &CheckOptions::property);

    session
        .def_prop_ro("reset_signal", [](const Session& s) { return resetSignal(s.config()); })
        .def_prop_ro("reset_active_low",
                     [](const Session& s) { return resetActiveLow(s.config()); })
        .def_prop_ro("last_report",
                     [](const Session& s) -> const CheckReport* { return s.lastReport(); },
                     nb::rv_policy::reference_internal);
}

} // namespace

void bindSessionTypes(nb::module_& m) {
    nb::enum_<Session::State>(m, "SessionState")
        .value("EMPTY", Session::State::Empty)
        .value("ELABORATED", Session::State::Elaborated)
        .value("CONVERTED", Session::State::Converted)
        .value("PROVED", Session::State::Proved);

    SessionClass session(m, "Session");
    session.def(nb::init<>());
    bindDesign(session);
    bindOptions(session);
    bindChecks(session);
    bindExport(session);
    bindInspection(session);
}

} // namespace formalrnm::pybind
