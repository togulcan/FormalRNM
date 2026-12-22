// SPDX-License-Identifier: MIT
// Session inspection, reset, help, and exit Tcl commands.
#include "tcl_commands.hpp"

#ifdef FORMALRNM_HAS_TCL

#include "session_options.hpp"

#include <slang/ast/symbols/InstanceSymbols.h>

#include <iomanip>
#include <string>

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
    for (const auto& spec : sessionOptionSpecs()) {
        std::string lhs = "  " + std::string(spec.tclCommand) + " " + std::string(spec.valueSyntax);
        out << std::left << std::setw(28) << lhs << spec.description << '\n';
    }
    out << "  set_option <name> <val>   Set a named session option\n"
        << "  get_option <name>         Query a named session option\n"
        << "  select_property <name>    Restrict prove to one assert/cover property\n"
        << "  clear_property            Prove all assert/cover properties\n"
        << "  convert                   Convert elaborated AST into IR (returns signal count)\n"
        << "  dump_ir [-print]          Return the converted IR string (-print also writes stdout)\n"
        << "  check_assumes [-depth N]  Check assumption consistency (returns OK or UNSAT)\n"
        << "  check_vacuity [-depth N] [-property P]\n"
        << "      Check assumption consistency and assertion trigger reachability\n"
        << "  prove [-depth N] [-property P] [-engine E] [-no_coi] [-no_vacuity]\n"
        << "        [-strict_vacuity] [-no_simple_path] [-timeout MS] [-rlimit N]\n"
        << "        [-jobs N] [-vcd FILE] [-show_monitors]\n"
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

class GetStateCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"get_state"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const /*objv*/[],
                TclCommandContext& ctx) override {
        if (objc != 1)
            return setError(ip, "usage: get_state");
        return setStringResult(ip, stateToString(ctx.session.state()));
    }
};

class GetTopCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"get_top"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const /*objv*/[],
                TclCommandContext& ctx) override {
        if (objc != 1)
            return setError(ip, "usage: get_top");
        if (!ctx.session.design())
            return setStringResult(ip, "");
        return setStringResult(ip, std::string(ctx.session.design()->top().name));
    }
};

class ResetCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"reset"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const /*objv*/[],
                TclCommandContext& ctx) override {
        if (objc != 1)
            return setError(ip, "usage: reset");
        ctx.session.reset();
        return TCL_OK;
    }
};

class HelpCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"help"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const /*objv*/[],
                TclCommandContext& ctx) override {
        if (objc != 1)
            return setError(ip, "usage: help");
        printTclHelp(ctx.out);
        return TCL_OK;
    }
};

class QuitCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"quit"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const /*objv*/[],
                TclCommandContext& ctx) override {
        if (objc != 1)
            return setError(ip, "usage: quit");
        ctx.exitRequested = true;
        return TCL_OK;
    }
};

} // namespace

void registerUtilityCommands(TclCommandList& cmds) {
    cmds.push_back(std::make_unique<GetStateCommand>());
    cmds.push_back(std::make_unique<GetTopCommand>());
    cmds.push_back(std::make_unique<ResetCommand>());
    cmds.push_back(std::make_unique<HelpCommand>());
    cmds.push_back(std::make_unique<QuitCommand>());
}

} // namespace formalrnm::tcl

#endif // FORMALRNM_HAS_TCL
