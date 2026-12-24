// SPDX-License-Identifier: MIT
#include "bindings_internal.hpp"
#include "config_properties.hpp"

#include <nanobind/stl/map.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include <filesystem>
#include <stdexcept>
#include <string>
#include <utility>

namespace nb = nanobind;

namespace formalrnm::pybind {

namespace {

void setResetSignal(JobConfig& job, std::optional<std::string> signal) {
    if (!signal || signal->empty()) {
        job.convert.reset.reset();
        return;
    }
    const bool activeLow = resetActiveLow(job).value_or(true);
    job.convert.reset = ResetConfig{.signal = std::move(*signal), .activeLow = activeLow};
}

void setResetActiveLow(JobConfig& job, bool activeLow) {
    if (!job.convert.reset)
        throw std::invalid_argument("set reset_signal before reset_active_low");
    job.convert.reset->activeLow = activeLow;
}

} // namespace

void bindJobTypes(nb::module_& m) {
    nb::class_<JobConfig> job(m, "JobConfig");
    job.def(nb::init<>());

    const auto define = [&]<typename Section, typename T>(const char* name,
                                                          Section JobConfig::* section,
                                                          T Section::* member) {
        job.def_prop_rw(
            name, [section, member](const JobConfig& j) { return j.*section.*member; },
            [section, member](JobConfig& j, T value) { j.*section.*member = std::move(value); });
    };
    forEachConfigProperty(define);
    define("top", &JobConfig::frontend, &FrontendOptions::top);
    define("check_vacuity", &JobConfig::check, &CheckOptions::checkVacuity);
    define("property", &JobConfig::check, &CheckOptions::property);

    job.def_prop_rw("reset_signal", &resetSignal, &setResetSignal)
        .def_prop_rw("reset_active_low", &resetActiveLow, &setResetActiveLow)
        .def_rw("vcd_path", &JobConfig::vcdPath)
        .def_rw("dump_ir", &JobConfig::dumpIr);

    m.def("load_job", &JobConfigLoader::loadFile, nb::arg("path"),
          "Load a declarative TOML job configuration file.");
    m.def("parse_job_toml",
          [](const std::string& text, const std::string& baseDir) {
              return JobConfigLoader::parseToml(text, std::filesystem::path(baseDir));
          },
          nb::arg("text"), nb::arg("base_dir") = "",
          "Parse a declarative TOML job configuration from a string.");
}

} // namespace formalrnm::pybind
