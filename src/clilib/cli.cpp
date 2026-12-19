// SPDX-License-Identifier: MIT
#include "cli.hpp"

#include "tcl_shell.hpp"

#include <slang/ast/symbols/InstanceSymbols.h>

#include <charconv>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace formalrnm {

namespace {

uint32_t parsePositiveUint(std::string_view s, const char* flagName) {
    uint64_t val = 0;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), val);
    if (ec != std::errc{} || ptr != s.data() + s.size() || val == 0 || val > 100000) {
        throw std::runtime_error(std::string("invalid value for ") + flagName + ": '" +
                                 std::string(s) + "' (expected positive integer)");
    }
    return static_cast<uint32_t>(val);
}

std::string requireValue(int argc, const char* const* argv, int& i, std::string_view flag) {
    if (i + 1 >= argc)
        throw std::runtime_error("missing value for option '" + std::string(flag) + "'");
    return argv[++i];
}

int executeCheckJob(const JobConfig& job, std::ostream& out, std::ostream& err) {
    Session session;
    session.applyJob(job);

    if (!session.elaborate()) {
        err << session.lastDiagnostics();
        return 2;
    }
    if (!session.lastDiagnostics().empty())
        err << session.lastDiagnostics();

    const auto& ts = session.lower();
    if (job.dumpIr)
        out << ir::dump(ts) << '\n';

    const auto& report = session.prove();
    out << formatReport(ts, report, job.bmc.showMonitors);

    if (job.vcdPath) {
        if (session.writeVcd(*job.vcdPath))
            out << "Wrote counterexample VCD to " << *job.vcdPath << '\n';
    }

    return report.allPassed() ? 0 : 1;
}

int executeTclFile(const std::string& path, std::ostream& out, std::ostream& err) {
    TclShell shell(out, err);
    if (!shell.evalFile(path)) {
        err << "error: " << shell.lastResult() << '\n';
        return 2;
    }
    if (const auto* rep = shell.session().lastReport())
        return rep->allPassed() ? 0 : 1;
    return 0;
}

} // namespace

void printUsage(std::ostream& os) {
    os << "FormalRNM — Bounded Model Checker for SystemVerilog Real Number Models\n\n"
       << "Usage:\n"
       << "  formalrnm <script.tcl>                  Run a Tcl verification script\n"
       << "  formalrnm -f <script.tcl>               Run a Tcl verification script\n"
       << "  formalrnm tcl <script.tcl>              Run a Tcl verification script\n"
       << "  formalrnm shell | -i                    Start interactive Tcl shell\n"
       << "  formalrnm check <file.sv>... [options]  One-shot BMC check\n"
       << "  formalrnm run <job.toml|script.tcl> [override options]\n"
       << "  formalrnm elaborate <file.sv>... [--top <mod>] [-D <def>] [-I <dir>]\n"
       << "  formalrnm --help | --version\n\n"
       << "Options:\n"
       << "  --top <module>        Select top-level module\n"
       << "  --depth, -k <N>       BMC depth / max k-induction bound (default: 10)\n"
       << "  --engine <E>          Verification engine: bmc (default) or kinduction\n"
       << "  --kinduction          Shorthand for --engine kinduction (unbounded proofs)\n"
       << "  --no-coi              Disable Cone-of-Influence pruning\n"
       << "  --property, -p <name> Check only the named assertion\n"
       << "  -D, --define <M[=V]>  Add preprocessor macro (-DFORMAL is always defined)\n"
       << "  -I, --include <dir>   Add include search directory\n"
       << "  -G, --param <N=V>     Override top-level SV parameter\n"
       << "  --vcd <path>          Write first counterexample trace to VCD file\n"
       << "  --dump-ir             Print lowered TransitionSystem IR before checking\n"
       << "  --show-monitors       Include internal monitor signals in traces/VCD\n"
       << "  -h, --help            Show this help message\n"
       << "  -V, --version         Show version\n";
}

CliCommand parseCliArgs(int argc, const char* const* argv) {
    CliCommand cmd;
    if (argc <= 1) {
        cmd.kind = CliCommand::Kind::Help;
        return cmd;
    }

    std::string_view sub = argv[1];
    if (sub == "-h" || sub == "--help" || sub == "help") {
        cmd.kind = CliCommand::Kind::Help;
        return cmd;
    }
    if (sub == "-V" || sub == "--version" || sub == "version") {
        cmd.kind = CliCommand::Kind::Version;
        return cmd;
    }
    if (sub == "shell" || sub == "-i" || sub == "--interactive") {
        if (argc > 2)
            throw std::runtime_error("'shell' does not accept extra arguments");
        cmd.kind = CliCommand::Kind::TclShell;
        return cmd;
    }

    // Direct Tcl script invocation: `formalrnm script.tcl`
    if (sub.ends_with(".tcl")) {
        if (argc > 2)
            throw std::runtime_error("unexpected extra argument '" + std::string(argv[2]) +
                                     "' after Tcl script");
        cmd.kind = CliCommand::Kind::RunTcl;
        cmd.tclFile = std::string(sub);
        return cmd;
    }

    // Explicit Tcl script invocation: `formalrnm -f script.tcl` or `formalrnm tcl script.tcl`
    if (sub == "-f" || sub == "tcl") {
        if (argc < 3)
            throw std::runtime_error("'" + std::string(sub) + "' requires a <script.tcl> file");
        if (argc > 3)
            throw std::runtime_error("'" + std::string(sub) + "' expects a single <script.tcl> file");
        cmd.kind = CliCommand::Kind::RunTcl;
        cmd.tclFile = argv[2];
        return cmd;
    }

    if (sub == "check") {
        cmd.kind = CliCommand::Kind::Check;
    } else if (sub == "run") {
        cmd.kind = CliCommand::Kind::RunJob;
    } else if (sub == "elaborate") {
        cmd.kind = CliCommand::Kind::Elaborate;
    } else {
        throw std::runtime_error("unknown command '" + std::string(sub) +
                                 "' (expected 'check', 'run', 'elaborate', 'tcl', 'shell', or '<script.tcl>')");
    }

    for (int i = 2; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            cmd.kind = CliCommand::Kind::Help;
            return cmd;
        } else if (arg == "--top") {
            if (cmd.kind == CliCommand::Kind::RunJob)
                throw std::runtime_error("'--top' is not supported with 'run' (set in TOML)");
            cmd.job.frontend.top = requireValue(argc, argv, i, arg);
        } else if (arg == "-D" || arg == "--define") {
            if (cmd.kind == CliCommand::Kind::RunJob)
                throw std::runtime_error("'-D/--define' is not supported with 'run'");
            cmd.job.frontend.defines.push_back(requireValue(argc, argv, i, arg));
        } else if (arg.starts_with("-D") && arg.size() > 2) {
            if (cmd.kind == CliCommand::Kind::RunJob)
                throw std::runtime_error("'-D' is not supported with 'run'");
            cmd.job.frontend.defines.emplace_back(arg.substr(2));
        } else if (arg == "-I" || arg == "--include") {
            if (cmd.kind == CliCommand::Kind::RunJob)
                throw std::runtime_error("'-I/--include' is not supported with 'run'");
            cmd.job.frontend.includeDirs.push_back(requireValue(argc, argv, i, arg));
        } else if (arg.starts_with("-I") && arg.size() > 2) {
            if (cmd.kind == CliCommand::Kind::RunJob)
                throw std::runtime_error("'-I' is not supported with 'run'");
            cmd.job.frontend.includeDirs.emplace_back(arg.substr(2));
        } else if (arg == "-G" || arg == "--param" || (arg.starts_with("-G") && arg.size() > 2)) {
            if (cmd.kind == CliCommand::Kind::RunJob)
                throw std::runtime_error("'-G/--param' is not supported with 'run'");
            std::string spec =
                (arg == "-G" || arg == "--param") ? requireValue(argc, argv, i, arg)
                                                  : std::string(arg.substr(2));
            auto eq = spec.find('=');
            if (eq == std::string::npos || eq == 0 || eq + 1 >= spec.size())
                throw std::runtime_error("invalid parameter override '" + spec +
                                         "' (expected NAME=VALUE)");
            cmd.job.frontend.params[spec.substr(0, eq)] = spec.substr(eq + 1);
        } else if (arg == "--depth" || arg == "-k") {
            if (cmd.kind == CliCommand::Kind::Elaborate)
                throw std::runtime_error("'--depth' is not valid for 'elaborate'");
            uint32_t d = parsePositiveUint(requireValue(argc, argv, i, arg), "--depth");
            if (cmd.kind == CliCommand::Kind::RunJob)
                cmd.overrideDepth = d;
            else
                cmd.job.bmc.depth = d;
        } else if (arg == "--engine" || arg == "--kinduction") {
            if (cmd.kind == CliCommand::Kind::Elaborate)
                throw std::runtime_error("'" + std::string(arg) + "' is not valid for 'elaborate'");
            Engine eng = Engine::KInduction;
            if (arg == "--engine") {
                std::string val = requireValue(argc, argv, i, arg);
                if (val == "bmc")
                    eng = Engine::Bmc;
                else if (val == "kinduction" || val == "k-induction" || val == "ind")
                    eng = Engine::KInduction;
                else
                    throw std::runtime_error("unknown engine '" + val +
                                             "' (expected 'bmc' or 'kinduction')");
            }
            if (cmd.kind == CliCommand::Kind::RunJob)
                cmd.overrideEngine = eng;
            else
                cmd.job.bmc.engine = eng;
        } else if (arg == "--no-coi") {
            if (cmd.kind == CliCommand::Kind::Elaborate)
                throw std::runtime_error("'--no-coi' is not valid for 'elaborate'");
            if (cmd.kind == CliCommand::Kind::RunJob)
                cmd.overrideEnableCoi = false;
            else
                cmd.job.bmc.enableCoi = false;
        } else if (arg == "--property" || arg == "-p") {
            if (cmd.kind == CliCommand::Kind::Elaborate)
                throw std::runtime_error("'--property' is not valid for 'elaborate'");
            std::string p = requireValue(argc, argv, i, arg);
            if (cmd.kind == CliCommand::Kind::RunJob)
                cmd.overrideProperty = std::move(p);
            else
                cmd.job.bmc.property = std::move(p);
        } else if (arg == "--vcd") {
            if (cmd.kind == CliCommand::Kind::Elaborate)
                throw std::runtime_error("'--vcd' is not valid for 'elaborate'");
            std::string v = requireValue(argc, argv, i, arg);
            if (cmd.kind == CliCommand::Kind::RunJob)
                cmd.overrideVcd = std::move(v);
            else
                cmd.job.vcdPath = std::move(v);
        } else if (arg == "--dump-ir") {
            if (cmd.kind == CliCommand::Kind::Elaborate)
                throw std::runtime_error("'--dump-ir' is not valid for 'elaborate'");
            if (cmd.kind == CliCommand::Kind::RunJob)
                cmd.overrideDumpIr = true;
            else
                cmd.job.dumpIr = true;
        } else if (arg == "--show-monitors") {
            if (cmd.kind == CliCommand::Kind::Elaborate)
                throw std::runtime_error("'--show-monitors' is not valid for 'elaborate'");
            if (cmd.kind == CliCommand::Kind::RunJob)
                cmd.overrideShowMonitors = true;
            else
                cmd.job.bmc.showMonitors = true;
        } else if (arg.starts_with("-")) {
            throw std::runtime_error("unknown option '" + std::string(arg) + "'");
        } else {
            if (cmd.kind == CliCommand::Kind::RunJob) {
                if (!cmd.jobFile.empty())
                    throw std::runtime_error("'run' expects a single <job.toml|script.tcl> file");
                cmd.jobFile = std::string(arg);
            } else {
                cmd.job.frontend.files.emplace_back(arg);
            }
        }
    }

    if (cmd.kind == CliCommand::Kind::RunJob) {
        if (cmd.jobFile.empty())
            throw std::runtime_error("'run' requires a <job.toml|script.tcl> file");
        // Allow `formalrnm run script.tcl` seamlessly.
        if (std::string_view(cmd.jobFile).ends_with(".tcl")) {
            if (cmd.overrideDepth || cmd.overrideProperty || cmd.overrideVcd ||
                cmd.overrideDumpIr || cmd.overrideShowMonitors) {
                throw std::runtime_error(
                    "TOML override flags cannot be combined with a .tcl script");
            }
            cmd.kind = CliCommand::Kind::RunTcl;
            cmd.tclFile = std::move(cmd.jobFile);
            cmd.jobFile.clear();
        }
    }
    if ((cmd.kind == CliCommand::Kind::Check || cmd.kind == CliCommand::Kind::Elaborate) &&
        cmd.job.frontend.files.empty()) {
        throw std::runtime_error("at least one SystemVerilog input file is required");
    }

    return cmd;
}

int runCli(int argc, const char* const* argv, std::ostream& out, std::ostream& err) {
    try {
        auto cmd = parseCliArgs(argc, argv);

        switch (cmd.kind) {
            case CliCommand::Kind::Help:
                printUsage(out);
                return 0;

            case CliCommand::Kind::Version:
                out << "formalrnm " << FORMALRNM_VERSION << '\n';
                return 0;

            case CliCommand::Kind::Elaborate: {
                Session session;
                session.applyJob(cmd.job);
                if (!session.elaborate()) {
                    err << session.lastDiagnostics();
                    return 2;
                }
                if (!session.lastDiagnostics().empty())
                    err << session.lastDiagnostics();
                out << "Elaborated top module: " << session.design()->top().name << '\n';
                return 0;
            }

            case CliCommand::Kind::Check:
                return executeCheckJob(cmd.job, out, err);

            case CliCommand::Kind::RunJob: {
                auto job = loadJobFile(cmd.jobFile);
                if (cmd.overrideDepth)
                    job.bmc.depth = *cmd.overrideDepth;
                if (cmd.overrideEngine)
                    job.bmc.engine = *cmd.overrideEngine;
                if (cmd.overrideEnableCoi)
                    job.bmc.enableCoi = *cmd.overrideEnableCoi;
                if (cmd.overrideProperty)
                    job.bmc.property = *cmd.overrideProperty;
                if (cmd.overrideVcd)
                    job.vcdPath = *cmd.overrideVcd;
                if (cmd.overrideDumpIr)
                    job.dumpIr = *cmd.overrideDumpIr;
                if (cmd.overrideShowMonitors)
                    job.bmc.showMonitors = *cmd.overrideShowMonitors;
                return executeCheckJob(job, out, err);
            }

            case CliCommand::Kind::RunTcl:
                return executeTclFile(cmd.tclFile, out, err);

            case CliCommand::Kind::TclShell: {
                TclShell shell(out, err);
                return shell.runRepl(std::cin);
            }
        }
    } catch (const std::exception& ex) {
        err << "error: " << ex.what() << '\n';
        return 2;
    }

    return 2;
}

} // namespace formalrnm
