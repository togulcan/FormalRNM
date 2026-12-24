// SPDX-License-Identifier: MIT
// Conversion and verification Tcl commands.
#include "tcl_commands.hpp"

#ifdef FORMALRNM_HAS_TCL

#include <algorithm>
#include <optional>

namespace formalrnm::tcl {

namespace {

/// Action that sets the session option `name` to the value of the Tcl option.
TclOptionParser::ValueAction setsOption(Session& session, std::string_view name) {
    return [&session, name](std::string_view value) { session.setOption(name, value); };
}

/// Action that sets the session option `name` to `value`.
TclOptionParser::Action fixesOption(Session& session, std::string_view name,
                                    std::string_view value) {
    return [&session, name, value] { session.setOption(name, value); };
}

TclOptionParser::ValueAction selectsProperty(Session& session) {
    return [&session](std::string_view value) { session.selectProperty(std::string(value)); };
}

std::string convert(TclCommandContext& ctx, const TclArgs&) {
    return std::to_string(ctx.session.convert().signals.size());
}

std::string dumpIr(TclCommandContext& ctx, const TclArgs& args) {
    bool print = false;
    TclOptionParser("usage: dump_ir [-print]").flag("-print", [&] { print = true; }).parse(args);
    std::string text = ir::dump(ctx.session.convert());
    if (print)
        ctx.out << text;
    return text;
}

std::string checkAssumes(TclCommandContext& ctx, const TclArgs& args) {
    TclOptionParser("usage: check_assumes [-depth N]")
        .value("-depth", setsOption(ctx.session, "depth"))
        .parse(args);

    const auto outcome = ctx.session.checkAssumptions();
    const char* step = ctx.session.transitionSystem()->stepName();
    if (outcome.conflictCycle) {
        ctx.out << "[UNSAT] Assumptions conflict at " << step << ' ' << *outcome.conflictCycle
                << '\n';
        return "UNSAT";
    }
    if (outcome.unknownCycle) {
        ctx.out << "[UNKNOWN] The solver gave up on the assumptions at " << step << ' '
                << *outcome.unknownCycle << '\n';
        return "UNKNOWN";
    }
    ctx.out << "[OK] Assumptions consistent up to depth " << ctx.session.checkOptions().depth
            << '\n';
    return "OK";
}

std::string checkVacuity(TclCommandContext& ctx, const TclArgs& args) {
    TclOptionParser("usage: check_vacuity [-depth N] [-property P]")
        .value("-depth", setsOption(ctx.session, "depth"))
        .value("-property", selectsProperty(ctx.session))
        .parse(args);

    const auto report = ctx.session.checkVacuity();
    ctx.out << formatVacuityReport(*ctx.session.transitionSystem(), report,
                                   ctx.session.checkOptions().showMonitors);
    return report.ok() ? "OK" : "VACUOUS";
}

/// One word for the outcome of `prove`.
std::string verdict(const CheckReport& report) {
    const auto& results = report.results;
    if (results.empty())
        return "UNKNOWN";
    const bool onlyCovers =
        std::ranges::all_of(results, [](const auto& r) { return r.isCover(); });
    const bool anyFail =
        std::ranges::any_of(results, [](const auto& r) { return r.status == CheckStatus::Fail; });
    if (anyFail)
        return "FAIL";
    if (report.hasUnknown())
        return "UNKNOWN";
    if (onlyCovers)
        return report.allPassed() ? "COVERED" : "UNREACHABLE";
    if (!report.allPassed())
        return "FAIL";
    return report.allProven() ? "PROVEN" : "PASS";
}

std::string prove(TclCommandContext& ctx, const TclArgs& args) {
    Session& session = ctx.session;
    std::optional<std::string> vcdPath;
    TclOptionParser("unknown option '{}' for prove (expected -depth, -property, -engine, -no_coi, "
                    "-no_vacuity, -strict_vacuity, -no_simple_path, -timeout, -rlimit, -jobs, "
                    "-vcd, -show_trace, -show_monitors)")
        .value("-depth", setsOption(session, "depth"))
        .value("-property", selectsProperty(session))
        .value("-engine", setsOption(session, "engine"))
        .flag("-no_coi", fixesOption(session, "coi", "0"))
        .flag("-no_vacuity", fixesOption(session, "vacuity", "0"))
        .flag("-strict_vacuity", fixesOption(session, "strict_vacuity", "1"))
        .flag("-no_simple_path", fixesOption(session, "simple_path", "0"))
        .value("-timeout", setsOption(session, "timeout_ms"))
        .value("-timeout_ms", setsOption(session, "timeout_ms"))
        .value("-rlimit", setsOption(session, "rlimit"))
        .value("-jobs", setsOption(session, "jobs"))
        .value("-vcd", [&](std::string_view path) { vcdPath = path; })
        .flag("-show_trace", fixesOption(session, "show_trace", "1"))
        .flag("-show_monitors", fixesOption(session, "show_monitors", "1"))
        .parse(args);

    const auto& report = session.prove();
    ctx.out << formatReport(*session.transitionSystem(), report,
                            {.showTrace = session.checkOptions().showTrace,
                             .includeMonitors = session.checkOptions().showMonitors});
    if (vcdPath && session.writeVcd(*vcdPath))
        ctx.out << "Wrote trace VCD to " << *vcdPath << '\n';
    return verdict(report);
}

} // namespace

void registerCheckCommands(TclCommandList& cmds) {
    constexpr size_t any = SimpleCommand::kAnyNumber;
    cmds.push_back(std::make_unique<SimpleCommand>("convert", "convert", 0, 0, convert));
    cmds.push_back(std::make_unique<SimpleCommand>("dump_ir", "dump_ir [-print]", 0, any, dumpIr));
    cmds.push_back(std::make_unique<SimpleCommand>("check_assumes", "check_assumes [-depth N]", 0,
                                                   any, checkAssumes));
    cmds.push_back(std::make_unique<SimpleCommand>(
        "check_vacuity", "check_vacuity [-depth N] [-property P]", 0, any, checkVacuity));
    cmds.push_back(std::make_unique<SimpleCommand>("prove", "prove [options]", 0, any, prove));
}

} // namespace formalrnm::tcl

#endif // FORMALRNM_HAS_TCL
