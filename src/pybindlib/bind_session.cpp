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
            "depth", [](const JobConfig& j) { return j.bmc.depth; },
            [](JobConfig& j, uint32_t d) { j.bmc.depth = d; })
        .def_prop_rw(
            "engine", [](const JobConfig& j) { return j.bmc.engine; },
            [](JobConfig& j, Engine e) { j.bmc.engine = e; })
        .def_prop_rw(
            "enable_coi", [](const JobConfig& j) { return j.bmc.enableCoi; },
            [](JobConfig& j, bool c) { j.bmc.enableCoi = c; })
        .def_prop_rw(
            "check_vacuity", [](const JobConfig& j) { return j.bmc.checkVacuity; },
            [](JobConfig& j, bool v) { j.bmc.checkVacuity = v; })
        .def_prop_rw(
            "strict_vacuity", [](const JobConfig& j) { return j.bmc.strictVacuity; },
            [](JobConfig& j, bool s) { j.bmc.strictVacuity = s; })
        .def_prop_rw(
            "property", [](const JobConfig& j) { return j.bmc.property; },
            [](JobConfig& j, std::optional<std::string> p) { j.bmc.property = std::move(p); })
        .def_prop_rw(
            "show_monitors", [](const JobConfig& j) { return j.bmc.showMonitors; },
            [](JobConfig& j, bool s) { j.bmc.showMonitors = s; })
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
        .def("format_trace",
             [](const Session& s, const Counterexample& cex, std::optional<bool> includeMonitors) {
                 const auto* ts = s.transitionSystem();
                 if (!ts)
                     throw std::logic_error("session has not been converted yet");
                 return ReportFormatter(*ts, includeMonitors.value_or(s.bmcOptions().showMonitors))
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
        .def_prop_ro("check_vacuity_enabled",
                     [](const Session& s) { return s.bmcOptions().checkVacuity; })
        .def_prop_ro("strict_vacuity",
                     [](const Session& s) { return s.bmcOptions().strictVacuity; })
        .def_prop_ro("selected_property", [](const Session& s) { return s.bmcOptions().property; })
        .def_prop_ro("show_monitors", [](const Session& s) { return s.bmcOptions().showMonitors; })
        .def_prop_ro("last_report",
                     [](const Session& s) -> const BmcReport* { return s.lastReport(); },
                     nb::rv_policy::reference_internal);
}

} // namespace formalrnm::pybind
