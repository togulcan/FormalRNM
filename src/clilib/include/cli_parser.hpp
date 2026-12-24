// SPDX-License-Identifier: MIT
//
// Command-line argument parser and usage printer for FormalRNM.
#pragma once

#include "cli_command.hpp"

#include <iosfwd>
#include <span>
#include <string_view>

namespace formalrnm {

class CliParser {
public:
    /// Parses argv into a `CliCommand`. Throws `std::runtime_error` on bad usage.
    CliCommand parse(int argc, const char* const* argv) const;

    /// Prints CLI usage help.
    static void printUsage(std::ostream& os);

private:
    /// Everything after the subcommand.
    using Args = std::span<const char* const>;

    static CliCommand parseScript(std::string_view subcommand, Args args);
    static CliCommand parseJob(std::string_view subcommand, CliCommand::Kind kind, Args args);
    static void addFile(CliCommand& cmd, std::string_view file);
    static void validate(CliCommand& cmd);
};

/// Parses argv into a `CliCommand`. Throws `std::runtime_error` on bad usage.
CliCommand parseCliArgs(int argc, const char* const* argv);

/// Prints CLI usage help.
void printUsage(std::ostream& os);

} // namespace formalrnm
