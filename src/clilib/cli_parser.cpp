// SPDX-License-Identifier: MIT
#include "cli_parser.hpp"

#include "cli_options.hpp"

#include <stdexcept>
#include <string>
#include <utility>

namespace formalrnm {

namespace {

std::string quoted(std::string_view s) { return "'" + std::string(s) + "'"; }

} // namespace

CliCommand CliParser::parse(int argc, const char* const* argv) const {
    CliCommand cmd;
    if (argc <= 1)
        return cmd;

    const std::string_view sub = argv[1];
    const Args args(argv + 2, static_cast<size_t>(argc - 2));

    if (sub == "-h" || sub == "--help" || sub == "help")
        return cmd;
    if (sub == "-V" || sub == "--version" || sub == "version") {
        cmd.kind = CliCommand::Kind::Version;
        return cmd;
    }
    if (sub == "shell" || sub == "-i" || sub == "--interactive") {
        if (!args.empty())
            throw std::runtime_error("'shell' does not accept extra arguments");
        cmd.kind = CliCommand::Kind::TclShell;
        return cmd;
    }
    if (sub == "-f" || sub == "tcl" || sub.ends_with(".tcl"))
        return parseScript(sub, args);
    if (sub == "check")
        return parseJob(sub, CliCommand::Kind::Check, args);
    if (sub == "export")
        return parseJob(sub, CliCommand::Kind::Export, args);
    if (sub == "run")
        return parseJob(sub, CliCommand::Kind::RunJob, args);
    if (sub == "elaborate")
        return parseJob(sub, CliCommand::Kind::Elaborate, args);

    throw std::runtime_error(
        "unknown command " + quoted(sub) +
        " (expected 'check', 'export', 'run', 'elaborate', 'tcl', 'shell', or '<script.tcl>')");
}

CliCommand CliParser::parseScript(std::string_view subcommand, Args args) {
    CliCommand cmd;
    cmd.kind = CliCommand::Kind::RunTcl;
    if (subcommand.ends_with(".tcl")) {
        if (!args.empty()) {
            throw std::runtime_error("unexpected extra argument " + quoted(args[0]) +
                                     " after Tcl script");
        }
        cmd.tclFile = subcommand;
        return cmd;
    }
    if (args.empty())
        throw std::runtime_error(quoted(subcommand) + " requires a <script.tcl> file");
    if (args.size() > 1)
        throw std::runtime_error(quoted(subcommand) + " expects a single <script.tcl> file");
    cmd.tclFile = args[0];
    return cmd;
}

CliCommand CliParser::parseJob(std::string_view subcommand, CliCommand::Kind kind, Args args) {
    CliCommand cmd;
    cmd.kind = kind;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        if (arg == "-h" || arg == "--help")
            return CliCommand{};
        if (!arg.starts_with("-")) {
            addFile(cmd, arg);
            continue;
        }

        const auto [option, joinedValue] = matchCliOption(arg);
        if (!option)
            throw std::runtime_error("unknown option " + quoted(arg));
        if (!option->acceptedBy(kind)) {
            // `run` takes everything about the design from the job file.
            const bool inJobFile = option->acceptedBy(CliCommand::Kind::Elaborate);
            throw std::runtime_error(quoted(option->names.front()) + " is not valid for " +
                                     quoted(subcommand) +
                                     (inJobFile ? " (set it in the job file)" : ""));
        }
        std::string value(joinedValue);
        if (option->takesValue && value.empty()) {
            if (++i >= args.size())
                throw std::runtime_error("missing value for option " + quoted(arg));
            value = args[i];
        }
        option->apply(cmd, value);
    }
    validate(cmd);
    return cmd;
}

void CliParser::addFile(CliCommand& cmd, std::string_view file) {
    if (cmd.kind != CliCommand::Kind::RunJob) {
        cmd.job.frontend.files.emplace_back(file);
        return;
    }
    if (!cmd.jobFile.empty())
        throw std::runtime_error("'run' expects a single <job.toml|script.tcl> file");
    cmd.jobFile = file;
}

void CliParser::validate(CliCommand& cmd) {
    if (cmd.reset.none && (cmd.reset.signal || cmd.reset.activeLow))
        throw std::runtime_error("'--no-reset' cannot be combined with '--reset'");

    if (cmd.kind != CliCommand::Kind::RunJob) {
        cmd.applyOverrides(cmd.job);
        if (cmd.job.frontend.files.empty())
            throw std::runtime_error("at least one SystemVerilog input file is required");
        return;
    }

    if (cmd.jobFile.empty())
        throw std::runtime_error("'run' requires a <job.toml|script.tcl> file");
    if (cmd.jobFile.ends_with(".tcl")) {
        if (cmd.hasOverrides())
            throw std::runtime_error("TOML override flags cannot be combined with a .tcl script");
        cmd.kind = CliCommand::Kind::RunTcl;
        cmd.tclFile = std::exchange(cmd.jobFile, {});
    }
}

CliCommand parseCliArgs(int argc, const char* const* argv) {
    return CliParser().parse(argc, argv);
}

void printUsage(std::ostream& os) {
    CliParser::printUsage(os);
}

} // namespace formalrnm
