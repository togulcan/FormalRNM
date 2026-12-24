// SPDX-License-Identifier: MIT
//
// Command dispatcher executing parsed `CliCommand` requests.
#pragma once

#include "cli_command.hpp"
#include "session.hpp"

#include <iosfwd>

namespace formalrnm {

class CliRunner {
public:
    CliRunner(std::ostream& out, std::ostream& err);

    /// Parses argv and executes the command.
    /// Exit codes:
    ///   0 = all checked properties passed (or elaborate/tcl/help/version succeeded)
    ///   1 = at least one property failed or returned UNKNOWN, there was no property to check, or
    ///       the assumptions contradict each other within the depth
    ///   2 = CLI usage, TOML, Tcl, elaboration, or conversion error
    int run(int argc, const char* const* argv);

    /// Executes an already-parsed `CliCommand`.
    int execute(const CliCommand& cmd);

private:
    /// Applies and elaborates `job`, and prints the diagnostics. Returns false on failure.
    bool load(Session& session, const JobConfig& job);

    int runElaborate(const JobConfig& job);
    int runCheck(const JobConfig& job);
    int runExport(const CliCommand& cmd);
    int runJob(const CliCommand& cmd);
    int runTcl(const std::string& path);
    int runShell();

    std::ostream& out_;
    std::ostream& err_;
};

/// Convenience entry point running the CLI against `out` and `err`.
int runCli(int argc, const char* const* argv, std::ostream& out, std::ostream& err);

} // namespace formalrnm
