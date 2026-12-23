// SPDX-License-Identifier: MIT
//
// Command-line argument parser and usage printer for FormalRNM.
#pragma once

#include "session.hpp"

#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>

namespace formalrnm {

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
    JobConfig job;        ///< Populated for Elaborate, Check, and Export.
    std::string jobFile;  ///< Populated for RunJob (.toml).
    std::string tclFile;  ///< Populated for RunTcl (.tcl).
    SmtFormat exportFormat = SmtFormat::Smt2;
    std::optional<std::string> exportOutput;
    std::string exportLogic;
    bool exportGetModel = false;
    std::optional<uint32_t> overrideDepth;
    std::optional<Engine> overrideEngine;
    std::optional<bool> overrideEnableCoi;
    std::optional<bool> overrideCheckVacuity;
    std::optional<bool> overrideStrictVacuity;
    std::optional<bool> overrideSimplePath;
    std::optional<uint32_t> overrideTimeoutMs;
    std::optional<uint64_t> overrideRlimit;
    std::optional<uint32_t> overrideJobs;
    std::optional<uint32_t> overrideMaxLoopIterations;
    std::optional<uint32_t> overrideMaxInlineDepth;
    bool overrideMultiClock = false;
    std::optional<std::string> overrideProperty;
    std::optional<std::string> overrideVcd;
    std::optional<bool> overrideDumpIr;
    std::optional<bool> overrideShowMonitors;
    std::optional<std::string> overrideReset;
    std::optional<bool> overrideResetActiveLow;
    std::optional<bool> overrideNoReset;
    std::optional<bool> pendingResetActiveLow;
    bool pendingNoReset = false;
};

class CliParser {
public:
    /// Parses argv into a `CliCommand`. Throws `std::runtime_error` on bad usage.
    CliCommand parse(int argc, const char* const* argv) const;

    /// Prints CLI usage help.
    static void printUsage(std::ostream& os);

private:
    static bool parseSubcommand(int argc, const char* const* argv, CliCommand& cmd);
    static bool parseOption(int argc, const char* const* argv, int& i, CliCommand& cmd);
    static void validateCommand(CliCommand& cmd);

    static Engine parseEngine(std::string_view val);
    static uint32_t parsePositiveUint(std::string_view s, const char* flagName);
    static uint32_t parseNonNegUint32(std::string_view s, const char* flagName, uint32_t maxVal);
    static uint64_t parseNonNegUint64(std::string_view s, const char* flagName);
    static std::string requireValue(int argc, const char* const* argv, int& i,
                                    std::string_view flag);
};

/// Parses argv into a `CliCommand`. Throws `std::runtime_error` on bad usage.
CliCommand parseCliArgs(int argc, const char* const* argv);

/// Prints CLI usage help.
void printUsage(std::ostream& os);

} // namespace formalrnm
