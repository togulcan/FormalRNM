// SPDX-License-Identifier: MIT
// Session inspection, reset, help, and exit Tcl commands.
#include "tcl_commands.hpp"

#ifdef FORMALRNM_HAS_TCL

#include "option_registry.hpp"

#include <slang/ast/symbols/InstanceSymbols.h>

#include <iomanip>
#include <string>
#include <utility>

namespace formalrnm::tcl {

namespace {

void printTclHelp(std::ostream& out) {
    out << "FormalRNM Tcl commands:\n"
        << "  (all commands are also available under ::frnm::*)\n"
        << "  read_sv [-define M[=V]]... [-incdir DIR]... <file.sv>...\n"
        << "      Stage SystemVerilog sources (aliases: analyze, frnm::read; bare `read`\n"
        << "      forwards open Tcl channels and `-nonewline` to `::tcl::read`)\n"
        << "  elaborate [-top MODULE] [-param NAME=VALUE]...\n"
        << "      Elaborate staged sources with -DFORMAL (returns top module name)\n"
        << "  set_top <module>          Select top-level module\n"
        << "  set_param <name> <value>  Override top-level SV parameter (-G name=value)\n"
        << "  clear_params              Clear parameter overrides\n"
        << "  add_define <M[=V]>        Add preprocessor macro\n"
        << "  add_include <dir>         Add include search directory\n"
        << "  set_reset <sig> [-active_low|-active_high] | -none\n"
        << "      Override reset signal (or -none to disable async-reset auto-inference)\n"
        << "  clear_reset               Restore default structural async-reset auto-inference\n";
    for (const auto& spec : optionSpecs()) {
        std::string lhs = "  " + std::string(spec.tclCommand) + " " + std::string(spec.valueSyntax);
        out << std::left << std::setw(28) << lhs << spec.description << '\n';
    }
    out << "  set_option <name> <val>   Set a named session option\n"
        << "  get_option <name>         Query a named session option\n"
        << "  select_property <name>    Restrict prove to one assert/cover property\n"
        << "  clear_property            Prove all assert/cover properties\n"
        << "  convert                   Convert elaborated AST into IR (returns signal count)\n"
        << "  dump_ir [-print]          Return the converted IR string (-print also writes stdout)\n"
        << "  check_assumes [-depth N]  Check assumption consistency (returns OK, UNSAT, or UNKNOWN)\n"
        << "  check_vacuity [-depth N] [-property P]\n"
        << "      Check assumption consistency and assertion trigger reachability\n"
        << "  prove [-depth N] [-property P] [-engine E] [-no_coi] [-no_vacuity]\n"
        << "        [-strict_vacuity] [-no_simple_path] [-timeout MS] [-rlimit N]\n"
        << "        [-jobs N] [-vcd FILE] [-show_trace] [-show_monitors]\n"
        << "      Run verification (returns PROVEN, PASS, FAIL, COVERED, UNREACHABLE, or UNKNOWN)\n"
        << "  write_vcd <path> [-property P]\n"
        << "      Write counterexample trace to VCD (returns 1 if written, 0 otherwise)\n"
        << "  write_smt2 <path> [-format smt2|vmt|chc] [-depth N] [-property P] [-no_coi]\n"
        << "      Write SMT-LIB2, VMT, or CHC-SMT2 encoding to file\n"
        << "  export_smt2 [-format smt2|vmt|chc] [-depth N] [-property P] [-no_coi] [-print]\n"
        << "      Return SMT-LIB2, VMT, or CHC-SMT2 encoding string (-print writes stdout)\n"
        << "  get_state                 Return session state (empty|elaborated|converted|proved)\n"
        << "  get_top                   Return elaborated top module name\n"
        << "  reset                     Clear session state and staged files\n"
        << "  help                      Show this command summary\n"
        << "  quit / exit               Exit interactive shell\n";
}

const char* toString(Session::State state) {
    switch (state) {
        case Session::State::Empty: return "empty";
        case Session::State::Elaborated: return "elaborated";
        case Session::State::Converted: return "converted";
        case Session::State::Proved: return "proved";
    }
    return "unknown";
}

} // namespace

void registerUtilityCommands(TclCommandList& cmds) {
    const auto add = [&](std::string_view name, SimpleCommand::Body body) {
        cmds.push_back(std::make_unique<SimpleCommand>(name, std::string(name), 0, 0,
                                                       std::move(body)));
    };

    add("get_state", [](TclCommandContext& ctx, const TclArgs&) {
        return std::string(toString(ctx.session.state()));
    });
    add("get_top", [](TclCommandContext& ctx, const TclArgs&) {
        const auto* design = ctx.session.design();
        return design ? std::string(design->top().name) : std::string();
    });
    add("reset", [](TclCommandContext& ctx, const TclArgs&) {
        ctx.session.reset();
        return std::string();
    });
    add("help", [](TclCommandContext& ctx, const TclArgs&) {
        printTclHelp(ctx.out);
        return std::string();
    });
    add("quit", [](TclCommandContext& ctx, const TclArgs&) {
        ctx.exitRequested = true;
        return std::string();
    });
}

} // namespace formalrnm::tcl

#endif // FORMALRNM_HAS_TCL
