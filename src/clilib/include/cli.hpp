// SPDX-License-Identifier: MIT
//
// Command-line interface for FormalRNM.
//
// Subcommands:
//   formalrnm check <file.sv>... [--top M] [--depth N] [--property P]
//                                [-D DEF] [-I DIR] [--vcd FILE] [--dump-ir]
//   formalrnm run <job.toml|script.tcl> [--depth N] [--property P] [--vcd FILE] [--dump-ir]
//   formalrnm elaborate <file.sv>... [--top M] [-D DEF] [-I DIR]
//   formalrnm [tcl | -f] <script.tcl>
//   formalrnm shell | -i
//   formalrnm --help | --version
#pragma once

#include "session.hpp"

#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>

namespace formalrnm {

struct CliCommand {
    enum class Kind : uint8_t {
        Help,
        Version,
        Elaborate,
        Check,
        RunJob,
        RunTcl,
        TclShell,
    };

    Kind kind = Kind::Help;
    JobConfig job;        ///< Populated for Elaborate and Check.
    std::string jobFile;  ///< Populated for RunJob (.toml).
    std::string tclFile;  ///< Populated for RunTcl (.tcl).
    std::optional<uint32_t> overrideDepth;
    std::optional<Engine> overrideEngine;
    std::optional<bool> overrideEnableCoi;
    std::optional<std::string> overrideProperty;
    std::optional<std::string> overrideVcd;
    std::optional<bool> overrideDumpIr;
    std::optional<bool> overrideShowMonitors;
};

/// Parses argv into a `CliCommand`. Throws `std::runtime_error` on bad usage.
CliCommand parseCliArgs(int argc, const char* const* argv);

/// Prints CLI usage help.
void printUsage(std::ostream& os);

/// Executes the CLI against `out` and `err`.
/// Exit codes:
///   0 = all checked properties passed (or elaborate/tcl/help/version succeeded)
///   1 = at least one property failed or returned UNKNOWN
///   2 = CLI usage, TOML, Tcl, elaboration, or lowering error
int runCli(int argc, const char* const* argv, std::ostream& out, std::ostream& err);

} // namespace formalrnm
