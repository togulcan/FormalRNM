// SPDX-License-Identifier: MIT
#include "bindings_internal.hpp"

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

void bindSessionTypes(nb::module_& m) {
    nb::enum_<Session::State>(m, "SessionState")
        .value("EMPTY", Session::State::Empty)
        .value("ELABORATED", Session::State::Elaborated)
        .value("CONVERTED", Session::State::Converted)
        .value("PROVED", Session::State::Proved);

    nb::class_<JobConfig>(m, "JobConfig")
        .def(nb::init<>())
        .def_prop_rw(
            "files", [](const JobConfig& j) { return j.frontend.files; },
            [](JobConfig& j, std::vector<std::string> v) { j.frontend.files = std::move(v); })
        .def_prop_rw(
            "top", [](const JobConfig& j) { return j.frontend.top; },
            [](JobConfig& j, std::optional<std::string> v) { j.frontend.top = std::move(v); })
        .def_prop_rw(
            "defines", [](const JobConfig& j) { return j.frontend.defines; },
            [](JobConfig& j, std::vector<std::string> v) { j.frontend.defines = std::move(v); })
        .def_prop_rw(
            "include_dirs", [](const JobConfig& j) { return j.frontend.includeDirs; },
            [](JobConfig& j, std::vector<std::string> v) { j.frontend.includeDirs = std::move(v); })
        .def_prop_rw(
            "params", [](const JobConfig& j) { return j.frontend.params; },
            [](JobConfig& j, std::map<std::string, std::string> p) {
                j.frontend.params = std::move(p);
            })
        .def_prop_rw(
            "reset_signal",
            [](const JobConfig& j) -> std::optional<std::string> {
                return j.convert.reset ? std::optional<std::string>(j.convert.reset->signal)
                                       : std::nullopt;
            },
            [](JobConfig& j, std::optional<std::string> sig) {
                if (!sig || sig->empty()) {
                    j.convert.reset.reset();
                } else {
                    bool activeLow = j.convert.reset ? j.convert.reset->activeLow : true;
                    j.convert.reset = ResetConfig{.signal = std::move(*sig), .activeLow = activeLow};
                }
            })
        .def_prop_rw(
            "reset_active_low",
            [](const JobConfig& j) -> std::optional<bool> {
                return j.convert.reset ? std::optional<bool>(j.convert.reset->activeLow)
                                       : std::nullopt;
            },
            [](JobConfig& j, bool activeLow) {
                if (!j.convert.reset)
                    throw std::invalid_argument("set reset_signal before reset_active_low");
                j.convert.reset->activeLow = activeLow;
            })
        .def_prop_rw(
            "auto_async_reset", [](const JobConfig& j) { return j.convert.autoAsyncReset; },
            [](JobConfig& j, bool v) { j.convert.autoAsyncReset = v; })
        .def_prop_rw(
            "multiclock", [](const JobConfig& j) { return j.convert.multiClock; },
            [](JobConfig& j, bool v) { j.convert.multiClock = v; })
        .def_prop_rw(
            "max_loop_iterations", [](const JobConfig& j) { return j.convert.maxLoopIterations; },
            [](JobConfig& j, uint32_t v) { j.convert.maxLoopIterations = v; })
        .def_prop_rw(
            "max_inline_depth", [](const JobConfig& j) { return j.convert.maxInlineDepth; },
            [](JobConfig& j, uint32_t v) { j.convert.maxInlineDepth = v; })
        .def_prop_rw(
            "depth", [](const JobConfig& j) { return j.check.depth; },
            [](JobConfig& j, uint32_t d) { j.check.depth = d; })
        .def_prop_rw(
            "engine", [](const JobConfig& j) { return j.check.engine; },
            [](JobConfig& j, Engine e) { j.check.engine = e; })
        .def_prop_rw(
            "enable_coi", [](const JobConfig& j) { return j.check.enableCoi; },
            [](JobConfig& j, bool c) { j.check.enableCoi = c; })
        .def_prop_rw(
            "check_vacuity", [](const JobConfig& j) { return j.check.checkVacuity; },
            [](JobConfig& j, bool v) { j.check.checkVacuity = v; })
        .def_prop_rw(
            "strict_vacuity", [](const JobConfig& j) { return j.check.strictVacuity; },
            [](JobConfig& j, bool s) { j.check.strictVacuity = s; })
        .def_prop_rw(
            "simple_path", [](const JobConfig& j) { return j.check.simplePath; },
            [](JobConfig& j, bool s) { j.check.simplePath = s; })
        .def_prop_rw(
            "timeout_ms", [](const JobConfig& j) { return j.check.timeoutMs; },
            [](JobConfig& j, uint32_t ms) { j.check.timeoutMs = ms; })
        .def_prop_rw(
            "rlimit", [](const JobConfig& j) { return j.check.rlimit; },
            [](JobConfig& j, uint64_t rl) { j.check.rlimit = rl; })
        .def_prop_rw(
            "jobs", [](const JobConfig& j) { return j.check.jobs; },
            [](JobConfig& j, uint32_t n) { j.check.jobs = n; })
        .def_prop_rw(
            "property", [](const JobConfig& j) { return j.check.property; },
            [](JobConfig& j, std::optional<std::string> p) { j.check.property = std::move(p); })
        .def_prop_rw(
            "show_monitors", [](const JobConfig& j) { return j.check.showMonitors; },
            [](JobConfig& j, bool s) { j.check.showMonitors = s; })
        .def_rw("vcd_path", &JobConfig::vcdPath)
        .def_rw("dump_ir", &JobConfig::dumpIr);

    m.def("load_job", &JobConfigLoader::loadFile, nb::arg("path"),
          "Load a declarative TOML job configuration file.");
    m.def("parse_job_toml",
          [](const std::string& text, const std::string& baseDir) {
              return JobConfigLoader::parseToml(text, baseDir.empty()
                                                          ? std::filesystem::path{}
                                                          : std::filesystem::path(baseDir));
          },
          nb::arg("text"), nb::arg("base_dir") = "",
          "Parse a declarative TOML job configuration from a string.");

    nb::class_<Session>(m, "Session")
        .def(nb::init<>())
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
        .def("apply_job", &Session::applyJob, nb::arg("job"), nb::rv_policy::reference_internal)
        .def("elaborate", &Session::elaborate,
             "Elaborate staged SystemVerilog sources with -DFORMAL.")
        .def("convert",
             [](Session& s) {
                 const auto& ts = s.convert();
                 return ts.signals;
             },
             "Convert elaborated AST into IR and return the signal table.")
        .def("set_depth", &Session::setDepth, nb::arg("depth"), nb::rv_policy::reference_internal)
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
                        for (const auto& spec : sessionOptionSpecs())
                            names.emplace_back(spec.name);
                        return names;
                    })
        .def("select_property", &Session::selectProperty, nb::arg("property_name"),
             nb::rv_policy::reference_internal)
        .def("clear_property_selection", &Session::clearPropertySelection,
             nb::rv_policy::reference_internal)
        .def("set_show_monitors", &Session::setShowMonitors, nb::arg("show"),
             nb::rv_policy::reference_internal)
        .def("prove", &Session::prove, nb::rv_policy::reference_internal,
             "Run Z3 formal verification on the converted design.")
        .def("check_assumptions", &Session::checkAssumptions,
             "Check whether assumptions remain jointly satisfiable up to depth.")
        .def("check_vacuity", &Session::checkVacuity,
             "Check assumption consistency and assertion trigger reachability.")
        .def("write_vcd", &Session::writeVcd, nb::arg("path"), nb::arg("property") = std::nullopt,
             "Write counterexample trace to a VCD file.")
        .def("export_smt",
             [](Session& s, SmtFormat fmt, std::optional<std::string> property,
                std::optional<uint32_t> depth, std::optional<bool> enableCoi, std::string logic,
                bool getModel) {
                 SmtExportOptions opts;
                 opts.format = fmt;
                 opts.depth = depth.value_or(s.checkOptions().depth);
                 opts.enableCoi = enableCoi.value_or(s.checkOptions().enableCoi);
                 opts.property = property ? std::move(property) : s.checkOptions().property;
                 opts.logic = std::move(logic);
                 opts.includeGetModel = getModel;
                 return s.exportSmt(fmt, opts.property, opts);
             },
             nb::arg("format") = SmtFormat::Smt2, nb::arg("property") = std::nullopt,
             nb::arg("depth") = std::nullopt, nb::arg("enable_coi") = std::nullopt,
             nb::arg("logic") = "", nb::arg("get_model") = false,
             "Export the converted design to SMT-LIB2, VMT, or CHC-SMT2 text.")
        .def("write_smt",
             [](Session& s, const std::string& path, SmtFormat fmt,
                std::optional<std::string> property, std::optional<uint32_t> depth,
                std::optional<bool> enableCoi, std::string logic, bool getModel) {
                 SmtExportOptions opts;
                 opts.format = fmt;
                 opts.depth = depth.value_or(s.checkOptions().depth);
                 opts.enableCoi = enableCoi.value_or(s.checkOptions().enableCoi);
                 opts.property = property ? std::move(property) : s.checkOptions().property;
                 opts.logic = std::move(logic);
                 opts.includeGetModel = getModel;
                 s.writeSmt(path, fmt, opts.property, opts);
             },
             nb::arg("path"), nb::arg("format") = SmtFormat::Smt2,
             nb::arg("property") = std::nullopt, nb::arg("depth") = std::nullopt,
             nb::arg("enable_coi") = std::nullopt, nb::arg("logic") = "",
             nb::arg("get_model") = false,
             "Write the converted design to an SMT-LIB2, VMT, or CHC-SMT2 file.")
        .def("format_trace",
             [](const Session& s, const Counterexample& cex, std::optional<bool> includeMonitors) {
                 const auto* ts = s.transitionSystem();
                 if (!ts)
                     throw std::logic_error("session has not been converted yet");
                 return ReportFormatter(*ts,
                                        includeMonitors.value_or(s.checkOptions().showMonitors))
                     .formatTrace(cex);
             },
             nb::arg("cex"), nb::arg("include_monitors") = std::nullopt)
        .def("dump_ir",
             [](const Session& s) {
                 const auto* ts = s.transitionSystem();
                 if (!ts)
                     throw std::logic_error("session has not been converted yet");
                 return ir::IrPrinter(*ts).dump();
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
                 bool showMon = includeMonitors.value_or(s.checkOptions().showMonitors);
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
                     })
        .def_prop_ro("files", [](const Session& s) { return s.frontendOptions().files; })
        .def_prop_ro("defines", [](const Session& s) { return s.frontendOptions().defines; })
        .def_prop_ro("include_dirs",
                     [](const Session& s) { return s.frontendOptions().includeDirs; })
        .def_prop_ro("params", [](const Session& s) { return s.frontendOptions().params; })
        .def_prop_ro("reset_signal",
                     [](const Session& s) -> std::optional<std::string> {
                         return s.convertOptions().reset
                                    ? std::optional<std::string>(s.convertOptions().reset->signal)
                                    : std::nullopt;
                     })
        .def_prop_ro("reset_active_low",
                     [](const Session& s) -> std::optional<bool> {
                         return s.convertOptions().reset
                                    ? std::optional<bool>(s.convertOptions().reset->activeLow)
                                    : std::nullopt;
                     })
        .def_prop_ro("auto_async_reset",
                     [](const Session& s) { return s.convertOptions().autoAsyncReset; })
        .def_prop_ro("multiclock", [](const Session& s) { return s.convertOptions().multiClock; })
        .def_prop_ro("max_loop_iterations",
                     [](const Session& s) { return s.convertOptions().maxLoopIterations; })
        .def_prop_ro("max_inline_depth",
                     [](const Session& s) { return s.convertOptions().maxInlineDepth; })
        .def_prop_ro("depth", [](const Session& s) { return s.checkOptions().depth; })
        .def_prop_ro("engine", [](const Session& s) { return s.checkOptions().engine; })
        .def_prop_ro("enable_coi", [](const Session& s) { return s.checkOptions().enableCoi; })
        .def_prop_ro("check_vacuity_enabled",
                     [](const Session& s) { return s.checkOptions().checkVacuity; })
        .def_prop_ro("strict_vacuity",
                     [](const Session& s) { return s.checkOptions().strictVacuity; })
        .def_prop_ro("simple_path", [](const Session& s) { return s.checkOptions().simplePath; })
        .def_prop_ro("timeout_ms", [](const Session& s) { return s.checkOptions().timeoutMs; })
        .def_prop_ro("rlimit", [](const Session& s) { return s.checkOptions().rlimit; })
        .def_prop_ro("jobs", [](const Session& s) { return s.checkOptions().jobs; })
        .def_prop_ro("selected_property",
                     [](const Session& s) { return s.checkOptions().property; })
        .def_prop_ro("show_monitors",
                     [](const Session& s) { return s.checkOptions().showMonitors; })
        .def_prop_ro("last_report",
                     [](const Session& s) -> const CheckReport* { return s.lastReport(); },
                     nb::rv_policy::reference_internal);
}

} // namespace formalrnm::pybind
