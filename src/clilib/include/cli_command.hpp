// SPDX-License-Identifier: MIT
//
// A parsed FormalRNM command line.
#pragma once

#include "job_config.hpp"
#include "smt_exporter.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace formalrnm {

/// The reset that the command line asks for.
struct ResetOverride {
    bool none = false;                 ///< --no-reset
    std::optional<std::string> signal; ///< --reset
    std::optional<bool> activeLow;     ///< --reset-active-low, --reset-active-high, or `!signal`

    /// Throws `std::runtime_error` if a polarity is given but there is no reset signal.
    void applyTo(ConvertOptions& convert) const;
};

struct CliCommand {
    enum class Kind : uint8_t {
        Help,
        Version,
        Elaborate,
        Check,
        Export,
        RunJob,
        RunTcl,
        TclShell,
    };

    Kind kind = Kind::Help;
    JobConfig job;       ///< The complete job for Elaborate, Check, and Export.
    std::string jobFile; ///< Populated for RunJob (.toml).
    std::string tclFile; ///< Populated for RunTcl (.tcl).
    SmtFormat exportFormat = SmtFormat::Smt2;
    std::optional<std::string> exportOutput;
    std::string exportLogic;
    bool exportGetModel = false;

    /// The changes that the options ask for, in the order of the command line. They apply to
    /// `job`, or to the job file of RunJob.
    std::vector<std::function<void(JobConfig&)>> overrides;
    ResetOverride reset;

    bool hasOverrides() const;
    void applyOverrides(JobConfig& target) const;
};

} // namespace formalrnm
