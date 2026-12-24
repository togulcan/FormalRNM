// SPDX-License-Identifier: MIT
#include "cli_options.hpp"

#include "option_registry.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace formalrnm {

namespace {

using Kind = CliCommand::Kind;
using Commands = std::vector<Kind>;
using Apply = std::function<void(CliCommand&, const std::string&)>;

const Commands kDesign{Kind::Check, Kind::Export, Kind::Elaborate};
const Commands kConversion{Kind::Check, Kind::Export, Kind::RunJob};
const Commands kVerification{Kind::Check, Kind::RunJob};
const Commands kExport{Kind::Export};

/// Records a change of the job.
template <typename Change>
Apply changesJob(Change change) {
    return [change](CliCommand& cmd, const std::string& value) {
        cmd.overrides.emplace_back([change, value](JobConfig& job) { change(job, value); });
    };
}

/// Sets the registered option `name` to the value that follows `flag`.
Apply setsOption(std::string_view name, std::string_view flag) {
    return [name, flag](CliCommand& cmd, const std::string& value) {
        const OptionSpec& spec = requireOption(name);
        try {
            JobConfig scratch; // refuses a bad value now, even if the job file is read later
            spec.set(scratch, value, flag);
        } catch (const std::invalid_argument& ex) {
            throw std::runtime_error(ex.what());
        }
        cmd.overrides.emplace_back([&spec, value](JobConfig& job) { spec.set(job, value); });
    };
}

/// Sets the registered option `name` to a fixed value.
Apply fixesOption(std::string_view name, const char* value) {
    return [name, value](CliCommand& cmd, const std::string&) {
        const OptionSpec& spec = requireOption(name);
        cmd.overrides.emplace_back([&spec, value](JobConfig& job) { spec.set(job, value); });
    };
}

Apply setsPolarity(bool activeLow) {
    return [activeLow](CliCommand& cmd, const std::string&) { cmd.reset.activeLow = activeLow; };
}

void setReset(CliCommand& cmd, const std::string& value) {
    const bool negated = value.starts_with('!');
    std::string signal = value.substr(negated ? 1 : 0);
    if (signal.empty())
        throw std::runtime_error("'--reset' requires a non-empty signal name");
    // `!name` states the polarity, so it must not be taken from the job file.
    if (negated)
        cmd.reset.activeLow = true;
    cmd.reset.signal = std::move(signal);
}

void setParam(CliCommand& cmd, const std::string& value) {
    const auto eq = value.find('=');
    if (eq == std::string::npos || eq == 0 || eq + 1 >= value.size()) {
        throw std::runtime_error("invalid parameter override '" + value +
                                 "' (expected NAME=VALUE)");
    }
    changesJob([eq](JobConfig& job, const std::string& v) {
        job.frontend.params[v.substr(0, eq)] = v.substr(eq + 1);
    })(cmd, value);
}

CliOption flag(std::vector<std::string_view> names, std::string_view usage, std::string_view help,
               Commands commands, Apply apply) {
    return {std::move(names), usage, help, std::move(commands), false, false, std::move(apply)};
}

CliOption withValue(std::vector<std::string_view> names, std::string_view usage,
                    std::string_view help, Commands commands, Apply apply) {
    return {std::move(names), usage, help, std::move(commands), true, false, std::move(apply)};
}

CliOption withJoinedValue(std::vector<std::string_view> names, std::string_view usage,
                          std::string_view help, Commands commands, Apply apply) {
    return {std::move(names), usage, help, std::move(commands), true, true, std::move(apply)};
}

std::vector<CliOption> makeOptions() {
    return {
        withValue({"--top"}, "--top <module>", "Select top-level module", kDesign,
                  changesJob([](JobConfig& job, const std::string& v) { job.frontend.top = v; })),
        withValue({"--reset"}, "--reset <signal>",
                  "Explicit reset signal for sync/async init (default: auto async)", kConversion,
                  setReset),
        flag({"--reset-active-low"}, "--reset-active-low",
             "Interpret --reset as active-low (!rst)", kConversion, setsPolarity(true)),
        flag({"--reset-active-high"}, "--reset-active-high",
             "Interpret --reset as active-high (rst)", kConversion, setsPolarity(false)),
        flag({"--no-reset"}, "--no-reset",
             "Disable async-reset auto-inference (all regs start free)", kConversion,
             [](CliCommand& cmd, const std::string&) { cmd.reset.none = true; }),
        withValue({"--depth", "-k"}, "--depth, -k <N>",
                  "BMC depth / max k-induction bound (default: 10)", kConversion,
                  setsOption("depth", "--depth")),
        withValue({"--engine"}, "--engine <E>",
                  "Verification engine: bmc (default), kinduction, or spacer", kVerification,
                  setsOption("engine", "--engine")),
        flag({"--kinduction"}, "--kinduction",
             "Shorthand for --engine kinduction (unbounded proofs)", kVerification,
             fixesOption("engine", "kinduction")),
        flag({"--no-coi"}, "--no-coi", "Disable Cone-of-Influence pruning", kConversion,
             fixesOption("coi", "0")),
        flag({"--no-vacuity"}, "--no-vacuity", "Disable assumption sanity & vacuity checks",
             kVerification, fixesOption("vacuity", "0")),
        flag({"--strict-vacuity"}, "--strict-vacuity",
             "Fail if assumptions conflict or assertions are vacuous", kVerification,
             fixesOption("strict_vacuity", "1")),
        flag({"--no-simple-path"}, "--no-simple-path",
             "Disable simple-path state-distinctness in k-induction", kVerification,
             fixesOption("simple_path", "0")),
        withValue({"--timeout", "--timeout-ms"}, "--timeout <ms>",
                  "Per-solver-call timeout in ms (0 = unlimited)", kVerification,
                  setsOption("timeout_ms", "--timeout")),
        withValue({"--rlimit"}, "--rlimit <N>",
                  "Per-solver-call Z3 resource limit (0 = unlimited)", kVerification,
                  setsOption("rlimit", "--rlimit")),
        withValue({"--jobs", "-j"}, "--jobs, -j <N>",
                  "Parallel property workers (0 = auto, 1 = serial)", kVerification,
                  setsOption("jobs", "--jobs")),
        flag({"--multiclock"}, "--multiclock",
             "Model clocks as signals (multiple/derived clocks, @(sig) events)", kConversion,
             fixesOption("multiclock", "1")),
        withValue({"--max-loop-iterations"}, "--max-loop-iterations <N>",
                  "Static loop unroll cap (default: 256)", kConversion,
                  setsOption("max_loop_iterations", "--max-loop-iterations")),
        withValue({"--max-inline-depth"}, "--max-inline-depth <N>",
                  "Function/resolver inline depth cap (default: 16)", kConversion,
                  setsOption("max_inline_depth", "--max-inline-depth")),
        withValue({"--property", "-p"}, "--property, -p <name>",
                  "Check only the named assert/cover property", kConversion,
                  changesJob([](JobConfig& job, const std::string& v) { job.check.property = v; })),
        withJoinedValue({"-D", "--define"}, "-D, --define <M[=V]>",
                        "Add preprocessor macro (-DFORMAL is always defined)", kDesign,
                        changesJob([](JobConfig& job, const std::string& v) {
                            job.frontend.defines.push_back(v);
                        })),
        withJoinedValue({"-I", "--include"}, "-I, --include <dir>", "Add include search directory",
                        kDesign, changesJob([](JobConfig& job, const std::string& v) {
                            job.frontend.includeDirs.push_back(v);
                        })),
        withJoinedValue({"-G", "--param"}, "-G, --param <N=V>",
                        "Override top-level SV parameter", kDesign, setParam),
        withValue({"--vcd"}, "--vcd <path>", "Write first counterexample trace to VCD file",
                  kVerification,
                  changesJob([](JobConfig& job, const std::string& v) { job.vcdPath = v; })),
        withValue({"--format"}, "--format <F>",
                  "Export format for 'export': smt2 (default), vmt, or chc", kExport,
                  [](CliCommand& cmd, const std::string& v) {
                      cmd.exportFormat = parseSmtFormat(v);
                  }),
        withValue({"-o", "--output"}, "-o, --output <path>",
                  "Output path for 'export' (default: stdout)", kExport,
                  [](CliCommand& cmd, const std::string& v) { cmd.exportOutput = v; }),
        withValue({"--logic"}, "--logic <L>",
                  "Override (set-logic L) for 'export' (default: auto)", kExport,
                  [](CliCommand& cmd, const std::string& v) { cmd.exportLogic = v; }),
        flag({"--get-model"}, "--get-model", "Emit (get-model) for 'export --format smt2'",
             kExport, [](CliCommand& cmd, const std::string&) { cmd.exportGetModel = true; }),
        flag({"--dump-ir"}, "--dump-ir", "Print converted TransitionSystem IR before checking",
             kVerification,
             changesJob([](JobConfig& job, const std::string&) { job.dumpIr = true; })),
        flag({"--show-trace"}, "--show-trace",
             "Print counterexamples and cover traces as tables", kVerification,
             fixesOption("show_trace", "1")),
        flag({"--show-monitors"}, "--show-monitors",
             "Include internal monitor signals in traces/VCD", kVerification,
             fixesOption("show_monitors", "1")),
    };
}

} // namespace

bool CliOption::acceptedBy(CliCommand::Kind kind) const {
    return std::ranges::find(commands, kind) != commands.end();
}

const std::vector<CliOption>& cliOptions() {
    static const std::vector<CliOption> kOptions = makeOptions();
    return kOptions;
}

CliOptionMatch matchCliOption(std::string_view arg) {
    for (const auto& option : cliOptions()) {
        if (std::ranges::find(option.names, arg) != option.names.end())
            return {&option, {}};
    }
    for (const auto& option : cliOptions()) {
        const std::string_view shortName = option.names.front();
        if (option.joinsValue && arg.starts_with(shortName))
            return {&option, arg.substr(shortName.size())};
    }
    return {};
}

} // namespace formalrnm
