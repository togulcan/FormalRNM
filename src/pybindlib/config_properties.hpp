// SPDX-License-Identifier: MIT
// The configuration as Python properties: writable on JobConfig, read-only on Session.
#pragma once

#include "job_config.hpp"

#include <optional>
#include <string>

namespace formalrnm::pybind {

/// Calls `define(name, section, member)` for every setting that both classes show under the same
/// name.
template <typename Define>
void forEachConfigProperty(Define&& define) {
    define("files", &JobConfig::frontend, &FrontendOptions::files);
    define("defines", &JobConfig::frontend, &FrontendOptions::defines);
    define("include_dirs", &JobConfig::frontend, &FrontendOptions::includeDirs);
    define("params", &JobConfig::frontend, &FrontendOptions::params);
    define("auto_async_reset", &JobConfig::convert, &ConvertOptions::autoAsyncReset);
    define("multiclock", &JobConfig::convert, &ConvertOptions::multiClock);
    define("max_loop_iterations", &JobConfig::convert, &ConvertOptions::maxLoopIterations);
    define("max_inline_depth", &JobConfig::convert, &ConvertOptions::maxInlineDepth);
    define("depth", &JobConfig::check, &CheckOptions::depth);
    define("engine", &JobConfig::check, &CheckOptions::engine);
    define("enable_coi", &JobConfig::check, &CheckOptions::enableCoi);
    define("strict_vacuity", &JobConfig::check, &CheckOptions::strictVacuity);
    define("simple_path", &JobConfig::check, &CheckOptions::simplePath);
    define("timeout_ms", &JobConfig::check, &CheckOptions::timeoutMs);
    define("rlimit", &JobConfig::check, &CheckOptions::rlimit);
    define("jobs", &JobConfig::check, &CheckOptions::jobs);
    define("show_monitors", &JobConfig::check, &CheckOptions::showMonitors);
}

inline std::optional<std::string> resetSignal(const JobConfig& job) {
    return job.convert.reset ? std::optional(job.convert.reset->signal) : std::nullopt;
}

inline std::optional<bool> resetActiveLow(const JobConfig& job) {
    return job.convert.reset ? std::optional(job.convert.reset->activeLow) : std::nullopt;
}

} // namespace formalrnm::pybind
