// SPDX-License-Identifier: MIT
#include "cli_parser.hpp"

#include <charconv>
#include <ostream>
#include <stdexcept>

namespace formalrnm {

uint32_t CliParser::parsePositiveUint(std::string_view s, const char* flagName) {
    uint64_t val = 0;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), val);
    if (ec != std::errc{} || ptr != s.data() + s.size() || val == 0 || val > 100000) {
        throw std::runtime_error(std::string("invalid value for ") + flagName + ": '" +
                                 std::string(s) + "' (expected positive integer)");
    }
    return static_cast<uint32_t>(val);
}

uint32_t CliParser::parseNonNegUint32(std::string_view s, const char* flagName, uint32_t maxVal) {
    uint64_t val = 0;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), val);
    if (ec != std::errc{} || ptr != s.data() + s.size() || val > maxVal) {
        throw std::runtime_error(std::string("invalid value for ") + flagName + ": '" +
                                 std::string(s) + "' (expected integer in [0, " +
                                 std::to_string(maxVal) + "])");
    }
    return static_cast<uint32_t>(val);
}

uint64_t CliParser::parseNonNegUint64(std::string_view s, const char* flagName) {
    uint64_t val = 0;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), val);
    if (ec != std::errc{} || ptr != s.data() + s.size()) {
        throw std::runtime_error(std::string("invalid value for ") + flagName + ": '" +
                                 std::string(s) + "' (expected non-negative integer)");
    }
    return val;
}

Engine CliParser::parseEngine(std::string_view val) {
    if (auto engine = engineFromString(val))
        return *engine;
    throw std::runtime_error("unknown engine '" + std::string(val) +
                             "' (expected " + std::string(kEngineNames) + ")");
}

std::string CliParser::requireValue(int argc, const char* const* argv, int& i,
                                    std::string_view flag) {
    if (i + 1 >= argc)
        throw std::runtime_error("missing value for option '" + std::string(flag) + "'");
    return argv[++i];
}

void CliParser::printUsage(std::ostream& os) {
    os << "FormalRNM — Bounded Model Checker for SystemVerilog Real Number Models\n\n"
       << "Usage:\n"
       << "  formalrnm <script.tcl>                  Run a Tcl verification script\n"
       << "  formalrnm -f <script.tcl>               Run a Tcl verification script\n"
       << "  formalrnm tcl <script.tcl>              Run a Tcl verification script\n"
       << "  formalrnm shell | -i                    Start interactive Tcl shell\n"
       << "  formalrnm check <file.sv>... [options]  One-shot BMC check\n"
       << "  formalrnm export <file.sv>... [options] Export SMT-LIB2, VMT, or CHC-SMT2\n"
       << "  formalrnm run <job.toml|script.tcl> [override options]\n"
       << "  formalrnm elaborate <file.sv>... [--top <mod>] [-D <def>] [-I <dir>]\n"
       << "  formalrnm --help | --version\n\n"
       << "Options:\n"
       << "  --top <module>        Select top-level module\n"
       << "  --reset <signal>      Explicit reset signal for sync/async init (default: auto async)\n"
       << "  --reset-active-low    Interpret --reset as active-low (!rst)\n"
       << "  --reset-active-high   Interpret --reset as active-high (rst)\n"
       << "  --no-reset            Disable async-reset auto-inference (all regs start free)\n"
       << "  --depth, -k <N>       BMC depth / max k-induction bound (default: 10)\n"
       << "  --engine <E>          Verification engine: bmc (default), kinduction, or spacer\n"
       << "  --kinduction          Shorthand for --engine kinduction (unbounded proofs)\n"
       << "  --no-coi              Disable Cone-of-Influence pruning\n"
       << "  --no-vacuity          Disable assumption sanity & vacuity checks\n"
       << "  --strict-vacuity      Fail if assumptions conflict or assertions are vacuous\n"
       << "  --no-simple-path      Disable simple-path state-distinctness in k-induction\n"
       << "  --timeout <ms>        Per-solver-call timeout in ms (0 = unlimited)\n"
       << "  --rlimit <N>          Per-solver-call Z3 resource limit (0 = unlimited)\n"
       << "  --jobs, -j <N>        Parallel property workers (0 = auto, 1 = serial)\n"
       << "  --multiclock              Model clocks as signals (multiple/derived clocks, @(sig) events)\n"
       << "  --max-loop-iterations <N> Static loop unroll cap (default: 256)\n"
       << "  --max-inline-depth <N>    Function/resolver inline depth cap (default: 16)\n"
       << "  --property, -p <name> Check only the named assert/cover property\n"
       << "  -D, --define <M[=V]>  Add preprocessor macro (-DFORMAL is always defined)\n"
       << "  -I, --include <dir>   Add include search directory\n"
       << "  -G, --param <N=V>     Override top-level SV parameter\n"
       << "  --vcd <path>          Write first counterexample trace to VCD file\n"
       << "  --format <F>          Export format for 'export': smt2 (default), vmt, or chc\n"
       << "  -o, --output <path>   Output path for 'export' (default: stdout)\n"
       << "  --logic <L>           Override (set-logic L) for 'export' (default: auto)\n"
       << "  --get-model           Emit (get-model) for 'export --format smt2'\n"
       << "  --dump-ir             Print converted TransitionSystem IR before checking\n"
       << "  --show-monitors       Include internal monitor signals in traces/VCD\n"
       << "  -h, --help            Show this help message\n"
       << "  -V, --version         Show version\n";
}

bool CliParser::parseSubcommand(int argc, const char* const* argv, CliCommand& cmd) {
    if (argc <= 1) {
        cmd.kind = CliCommand::Kind::Help;
        return true;
    }

    std::string_view sub = argv[1];
    if (sub == "-h" || sub == "--help" || sub == "help") {
        cmd.kind = CliCommand::Kind::Help;
        return true;
    }
    if (sub == "-V" || sub == "--version" || sub == "version") {
        cmd.kind = CliCommand::Kind::Version;
        return true;
    }
    if (sub == "shell" || sub == "-i" || sub == "--interactive") {
        if (argc > 2)
            throw std::runtime_error("'shell' does not accept extra arguments");
        cmd.kind = CliCommand::Kind::TclShell;
        return true;
    }

    // Direct Tcl script invocation: `formalrnm script.tcl`
    if (sub.ends_with(".tcl")) {
        if (argc > 2) {
            throw std::runtime_error("unexpected extra argument '" + std::string(argv[2]) +
                                     "' after Tcl script");
        }
        cmd.kind = CliCommand::Kind::RunTcl;
        cmd.tclFile = std::string(sub);
        return true;
    }

    // Explicit Tcl script invocation: `formalrnm -f script.tcl` or `formalrnm tcl script.tcl`
    if (sub == "-f" || sub == "tcl") {
        if (argc < 3)
            throw std::runtime_error("'" + std::string(sub) + "' requires a <script.tcl> file");
        if (argc > 3) {
            throw std::runtime_error("'" + std::string(sub) +
                                     "' expects a single <script.tcl> file");
        }
        cmd.kind = CliCommand::Kind::RunTcl;
        cmd.tclFile = argv[2];
        return true;
    }

    if (sub == "check") {
        cmd.kind = CliCommand::Kind::Check;
        return false;
    }
    if (sub == "export") {
        cmd.kind = CliCommand::Kind::Export;
        return false;
    }
    if (sub == "run") {
        cmd.kind = CliCommand::Kind::RunJob;
        return false;
    }
    if (sub == "elaborate") {
        cmd.kind = CliCommand::Kind::Elaborate;
        return false;
    }

    throw std::runtime_error(
        "unknown command '" + std::string(sub) +
        "' (expected 'check', 'export', 'run', 'elaborate', 'tcl', 'shell', or '<script.tcl>')");
}

bool CliParser::parseOption(int argc, const char* const* argv, int& i, CliCommand& cmd) {
    std::string_view arg = argv[i];
    if (arg == "-h" || arg == "--help") {
        cmd.kind = CliCommand::Kind::Help;
        return true;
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
        std::string spec = (arg == "-G" || arg == "--param") ? requireValue(argc, argv, i, arg)
                                                             : std::string(arg.substr(2));
        auto eq = spec.find('=');
        if (eq == std::string::npos || eq == 0 || eq + 1 >= spec.size()) {
            throw std::runtime_error("invalid parameter override '" + spec +
                                     "' (expected NAME=VALUE)");
        }
        cmd.job.frontend.params[spec.substr(0, eq)] = spec.substr(eq + 1);
    } else if (arg == "--depth" || arg == "-k") {
        if (cmd.kind == CliCommand::Kind::Elaborate)
            throw std::runtime_error("'--depth' is not valid for 'elaborate'");
        uint32_t d = parsePositiveUint(requireValue(argc, argv, i, arg), "--depth");
        if (cmd.kind == CliCommand::Kind::RunJob)
            cmd.overrideDepth = d;
        else
            cmd.job.check.depth = d;
    } else if (arg == "--engine" || arg == "--kinduction") {
        if (cmd.kind == CliCommand::Kind::Elaborate || cmd.kind == CliCommand::Kind::Export)
            throw std::runtime_error("'" + std::string(arg) + "' is not valid for this command");
        Engine eng = (arg == "--engine") ? parseEngine(requireValue(argc, argv, i, arg))
                                         : Engine::KInduction;
        if (cmd.kind == CliCommand::Kind::RunJob)
            cmd.overrideEngine = eng;
        else
            cmd.job.check.engine = eng;
    } else if (arg == "--no-coi") {
        if (cmd.kind == CliCommand::Kind::Elaborate)
            throw std::runtime_error("'--no-coi' is not valid for 'elaborate'");
        if (cmd.kind == CliCommand::Kind::RunJob)
            cmd.overrideEnableCoi = false;
        else
            cmd.job.check.enableCoi = false;
    } else if (arg == "--no-vacuity") {
        if (cmd.kind == CliCommand::Kind::Elaborate || cmd.kind == CliCommand::Kind::Export)
            throw std::runtime_error("'--no-vacuity' is not valid for this command");
        if (cmd.kind == CliCommand::Kind::RunJob)
            cmd.overrideCheckVacuity = false;
        else
            cmd.job.check.checkVacuity = false;
    } else if (arg == "--strict-vacuity") {
        if (cmd.kind == CliCommand::Kind::Elaborate || cmd.kind == CliCommand::Kind::Export)
            throw std::runtime_error("'--strict-vacuity' is not valid for this command");
        if (cmd.kind == CliCommand::Kind::RunJob)
            cmd.overrideStrictVacuity = true;
        else
            cmd.job.check.strictVacuity = true;
    } else if (arg == "--no-simple-path") {
        if (cmd.kind == CliCommand::Kind::Elaborate || cmd.kind == CliCommand::Kind::Export)
            throw std::runtime_error("'--no-simple-path' is not valid for this command");
        if (cmd.kind == CliCommand::Kind::RunJob)
            cmd.overrideSimplePath = false;
        else
            cmd.job.check.simplePath = false;
    } else if (arg == "--timeout" || arg == "--timeout-ms") {
        if (cmd.kind == CliCommand::Kind::Elaborate || cmd.kind == CliCommand::Kind::Export)
            throw std::runtime_error("'" + std::string(arg) + "' is not valid for this command");
        uint32_t ms = parseNonNegUint32(requireValue(argc, argv, i, arg), "--timeout", 86400000);
        if (cmd.kind == CliCommand::Kind::RunJob)
            cmd.overrideTimeoutMs = ms;
        else
            cmd.job.check.timeoutMs = ms;
    } else if (arg == "--rlimit") {
        if (cmd.kind == CliCommand::Kind::Elaborate || cmd.kind == CliCommand::Kind::Export)
            throw std::runtime_error("'--rlimit' is not valid for this command");
        uint64_t rl = parseNonNegUint64(requireValue(argc, argv, i, arg), "--rlimit");
        if (cmd.kind == CliCommand::Kind::RunJob)
            cmd.overrideRlimit = rl;
        else
            cmd.job.check.rlimit = rl;
    } else if (arg == "--jobs" || arg == "-j") {
        if (cmd.kind == CliCommand::Kind::Elaborate || cmd.kind == CliCommand::Kind::Export)
            throw std::runtime_error("'" + std::string(arg) + "' is not valid for this command");
        uint32_t j = parseNonNegUint32(requireValue(argc, argv, i, arg), "--jobs", 1024);
        if (cmd.kind == CliCommand::Kind::RunJob)
            cmd.overrideJobs = j;
        else
            cmd.job.check.jobs = j;
    } else if (arg == "--max-loop-iterations") {
        if (cmd.kind == CliCommand::Kind::Elaborate)
            throw std::runtime_error("'--max-loop-iterations' is not valid for 'elaborate'");
        uint32_t v = parsePositiveUint(requireValue(argc, argv, i, arg), "--max-loop-iterations");
        if (cmd.kind == CliCommand::Kind::RunJob)
            cmd.overrideMaxLoopIterations = v;
        else
            cmd.job.convert.maxLoopIterations = v;
    } else if (arg == "--multiclock") {
        if (cmd.kind == CliCommand::Kind::Elaborate)
            throw std::runtime_error("'--multiclock' is not valid for 'elaborate'");
        if (cmd.kind == CliCommand::Kind::RunJob)
            cmd.overrideMultiClock = true;
        else
            cmd.job.convert.multiClock = true;
    } else if (arg == "--max-inline-depth") {
        if (cmd.kind == CliCommand::Kind::Elaborate)
            throw std::runtime_error("'--max-inline-depth' is not valid for 'elaborate'");
        uint32_t v = parsePositiveUint(requireValue(argc, argv, i, arg), "--max-inline-depth");
        if (v > 1024)
            throw std::runtime_error("'--max-inline-depth' must be <= 1024");
        if (cmd.kind == CliCommand::Kind::RunJob)
            cmd.overrideMaxInlineDepth = v;
        else
            cmd.job.convert.maxInlineDepth = v;
    } else if (arg == "--property" || arg == "-p") {
        if (cmd.kind == CliCommand::Kind::Elaborate)
            throw std::runtime_error("'--property' is not valid for 'elaborate'");
        std::string p = requireValue(argc, argv, i, arg);
        if (cmd.kind == CliCommand::Kind::RunJob)
            cmd.overrideProperty = std::move(p);
        else
            cmd.job.check.property = std::move(p);
    } else if (arg == "--vcd") {
        if (cmd.kind == CliCommand::Kind::Elaborate || cmd.kind == CliCommand::Kind::Export)
            throw std::runtime_error("'--vcd' is not valid for this command");
        std::string v = requireValue(argc, argv, i, arg);
        if (cmd.kind == CliCommand::Kind::RunJob)
            cmd.overrideVcd = std::move(v);
        else
            cmd.job.vcdPath = std::move(v);
    } else if (arg == "--format") {
        if (cmd.kind != CliCommand::Kind::Export)
            throw std::runtime_error("'--format' is only valid for 'export'");
        cmd.exportFormat = parseSmtFormat(requireValue(argc, argv, i, arg));
    } else if (arg == "-o" || arg == "--output") {
        if (cmd.kind != CliCommand::Kind::Export)
            throw std::runtime_error("'" + std::string(arg) + "' is only valid for 'export'");
        cmd.exportOutput = requireValue(argc, argv, i, arg);
    } else if (arg == "--logic") {
        if (cmd.kind != CliCommand::Kind::Export)
            throw std::runtime_error("'--logic' is only valid for 'export'");
        cmd.exportLogic = requireValue(argc, argv, i, arg);
    } else if (arg == "--get-model") {
        if (cmd.kind != CliCommand::Kind::Export)
            throw std::runtime_error("'--get-model' is only valid for 'export'");
        cmd.exportGetModel = true;
    } else if (arg == "--dump-ir") {
        if (cmd.kind == CliCommand::Kind::Elaborate || cmd.kind == CliCommand::Kind::Export)
            throw std::runtime_error("'--dump-ir' is not valid for this command");
        if (cmd.kind == CliCommand::Kind::RunJob)
            cmd.overrideDumpIr = true;
        else
            cmd.job.dumpIr = true;
    } else if (arg == "--reset") {
        if (cmd.kind == CliCommand::Kind::Elaborate)
            throw std::runtime_error("'--reset' is not valid for 'elaborate'");
        std::string sig = requireValue(argc, argv, i, arg);
        if (sig.empty())
            throw std::runtime_error("'--reset' requires a non-empty signal name");
        if (sig[0] == '!') {
            sig.erase(sig.begin());
            if (sig.empty())
                throw std::runtime_error("'--reset' requires a signal name after '!'");
            // `!name` states the polarity, so it must not be taken from the job file.
            if (cmd.kind == CliCommand::Kind::RunJob)
                cmd.overrideResetActiveLow = true;
        }
        if (cmd.kind == CliCommand::Kind::RunJob)
            cmd.overrideReset = std::move(sig);
        else
            cmd.job.convert.reset = ResetConfig{.signal = std::move(sig), .activeLow = true};
    } else if (arg == "--reset-active-low" || arg == "--reset-active-high") {
        if (cmd.kind == CliCommand::Kind::Elaborate)
            throw std::runtime_error("'" + std::string(arg) + "' is not valid for 'elaborate'");
        bool activeLow = (arg == "--reset-active-low");
        if (cmd.kind == CliCommand::Kind::RunJob)
            cmd.overrideResetActiveLow = activeLow;
        else
            cmd.pendingResetActiveLow = activeLow;
    } else if (arg == "--no-reset") {
        if (cmd.kind == CliCommand::Kind::Elaborate)
            throw std::runtime_error("'--no-reset' is not valid for 'elaborate'");
        if (cmd.kind == CliCommand::Kind::RunJob) {
            cmd.overrideNoReset = true;
        } else {
            cmd.pendingNoReset = true;
            cmd.job.convert.autoAsyncReset = false;
        }
    } else if (arg == "--show-monitors") {
        if (cmd.kind == CliCommand::Kind::Elaborate || cmd.kind == CliCommand::Kind::Export)
            throw std::runtime_error("'--show-monitors' is not valid for this command");
        if (cmd.kind == CliCommand::Kind::RunJob)
            cmd.overrideShowMonitors = true;
        else
            cmd.job.check.showMonitors = true;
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
    return false;
}

void CliParser::validateCommand(CliCommand& cmd) {
    if (cmd.kind == CliCommand::Kind::RunJob) {
        if (cmd.jobFile.empty())
            throw std::runtime_error("'run' requires a <job.toml|script.tcl> file");
        // Allow `formalrnm run script.tcl` seamlessly.
        if (std::string_view(cmd.jobFile).ends_with(".tcl")) {
            if (cmd.overrideDepth || cmd.overrideEngine || cmd.overrideEnableCoi ||
                cmd.overrideCheckVacuity || cmd.overrideStrictVacuity || cmd.overrideSimplePath ||
                cmd.overrideTimeoutMs || cmd.overrideRlimit || cmd.overrideJobs ||
                cmd.overrideMaxLoopIterations || cmd.overrideMaxInlineDepth ||
                cmd.overrideProperty || cmd.overrideVcd || cmd.overrideDumpIr ||
                cmd.overrideShowMonitors || cmd.overrideReset || cmd.overrideResetActiveLow ||
                cmd.overrideNoReset || cmd.overrideMultiClock) {
                throw std::runtime_error(
                    "TOML override flags cannot be combined with a .tcl script");
            }
            cmd.kind = CliCommand::Kind::RunTcl;
            cmd.tclFile = std::move(cmd.jobFile);
            cmd.jobFile.clear();
        }
    }

    if (cmd.pendingNoReset && (cmd.job.convert.reset || cmd.pendingResetActiveLow))
        throw std::runtime_error("'--no-reset' cannot be combined with '--reset'");
    if (cmd.overrideNoReset && (cmd.overrideReset || cmd.overrideResetActiveLow))
        throw std::runtime_error("'--no-reset' cannot be combined with '--reset'");

    if (cmd.pendingResetActiveLow) {
        if (!cmd.job.convert.reset) {
            throw std::runtime_error(
                "'--reset-active-low'/'--reset-active-high' requires '--reset <signal>'");
        }
        cmd.job.convert.reset->activeLow = *cmd.pendingResetActiveLow;
    }

    if ((cmd.kind == CliCommand::Kind::Check || cmd.kind == CliCommand::Kind::Elaborate ||
         cmd.kind == CliCommand::Kind::Export) &&
        cmd.job.frontend.files.empty()) {
        throw std::runtime_error("at least one SystemVerilog input file is required");
    }
}

CliCommand CliParser::parse(int argc, const char* const* argv) const {
    CliCommand cmd;
    if (parseSubcommand(argc, argv, cmd))
        return cmd;

    for (int i = 2; i < argc; ++i) {
        if (parseOption(argc, argv, i, cmd))
            return cmd;
    }

    validateCommand(cmd);
    return cmd;
}

CliCommand parseCliArgs(int argc, const char* const* argv) {
    return CliParser().parse(argc, argv);
}

void printUsage(std::ostream& os) {
    CliParser::printUsage(os);
}

} // namespace formalrnm
