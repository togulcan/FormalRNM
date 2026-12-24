// SPDX-License-Identifier: MIT
// Design ingestion and elaboration Tcl commands.
#include "tcl_commands.hpp"

#ifdef FORMALRNM_HAS_TCL

#include <slang/ast/symbols/InstanceSymbols.h>

#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace formalrnm::tcl {

namespace {

/// Splits NAME=VALUE.
std::pair<std::string, std::string> splitParameter(std::string_view spec) {
    const auto eq = spec.find('=');
    if (eq == std::string_view::npos || eq == 0 || eq + 1 >= spec.size()) {
        throw std::runtime_error("invalid parameter override '" + std::string(spec) +
                                 "' (expected NAME=VALUE)");
    }
    return {std::string(spec.substr(0, eq)), std::string(spec.substr(eq + 1))};
}

class ReadCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override {
        return {"read", "read_sv", "analyze"};
    }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        const auto invoked = objView(objv[0]);
        if ((invoked == "read" || invoked == "::read") && readsChannel(ip, objc, objv))
            return forwardToTcl(ip, objc, objv);
        if (objc < 2)
            return setError(ip, "usage: read_sv [-define M[=V]]... [-incdir DIR]... <file.sv>...");

        std::vector<std::string> files = applyOptions(toArgs(objc, objv), ctx.session);
        if (files.empty())
            return setError(ip, "read requires at least one SystemVerilog file");
        ctx.session.readFiles(std::move(files));

        Tcl_Obj* listObj = Tcl_NewListObj(0, nullptr);
        for (const auto& f : ctx.session.frontendOptions().files) {
            Tcl_ListObjAppendElement(ip, listObj,
                                     Tcl_NewStringObj(f.c_str(), static_cast<TclSize>(f.size())));
        }
        Tcl_SetObjResult(ip, listObj);
        return TCL_OK;
    }

private:
    /// True for a call of Tcl's own `read`: with `-nonewline` or an open channel.
    static bool readsChannel(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[]) {
        if (objc < 2)
            return false;
        const std::string arg(objView(objv[1]));
        if (arg.starts_with("-"))
            return arg == "-nonewline";
        if (Tcl_GetChannel(ip, arg.c_str(), nullptr) != nullptr)
            return true;
        Tcl_ResetResult(ip);
        return false;
    }

    static int forwardToTcl(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[]) {
        std::vector<Tcl_Obj*> call(objv, objv + objc);
        call[0] = Tcl_NewStringObj("::tcl::read", -1);
        Tcl_IncrRefCount(call[0]);
        const int rc = Tcl_EvalObjv(ip, objc, call.data(), 0);
        Tcl_DecrRefCount(call[0]);
        return rc;
    }

    /// Applies the macros and include directories in `args`, and returns the files.
    static std::vector<std::string> applyOptions(const TclArgs& args, Session& session) {
        std::vector<std::string> files;
        for (size_t i = 0; i < args.size(); ++i) {
            const std::string_view arg = args[i];
            const bool isDefine = arg == "-define" || arg == "-D";
            if (isDefine || arg == "-incdir" || arg == "-I") {
                if (++i >= args.size())
                    throw std::runtime_error("missing value for " + std::string(arg));
                if (isDefine)
                    session.addDefine(std::string(args[i]));
                else
                    session.addIncludeDir(std::string(args[i]));
            } else if (arg.starts_with("-D")) {
                session.addDefine(std::string(arg.substr(2)));
            } else if (arg.starts_with("-I")) {
                session.addIncludeDir(std::string(arg.substr(2)));
            } else if (arg.starts_with("-")) {
                throw std::runtime_error("unknown option '" + std::string(arg) + "' for read");
            } else {
                files.emplace_back(arg);
            }
        }
        return files;
    }
};

std::string elaborate(TclCommandContext& ctx, const TclArgs& args) {
    Session& session = ctx.session;
    const auto addParam = [&](std::string_view spec) {
        const auto [name, value] = splitParameter(spec);
        session.setParam(name, value);
    };
    TclOptionParser("usage: elaborate [-top MODULE] [-param NAME=VALUE]...")
        .value("-top", [&](std::string_view top) { session.setTop(std::string(top)); })
        .value("-param", addParam)
        .value("-G", addParam)
        .parse(args);

    const bool ok = session.elaborate();
    const std::string& diagnostics = session.lastDiagnostics();
    ctx.err << diagnostics;
    if (!ok)
        throw std::runtime_error(diagnostics.empty() ? "elaboration failed" : diagnostics);

    const std::string top(session.design()->top().name);
    ctx.out << "Elaborated top module: " << top << '\n';
    return top;
}

std::string setReset(TclCommandContext& ctx, const TclArgs& args) {
    if (args[0] == "-none") {
        if (args.size() != 1)
            throw std::runtime_error("usage: set_reset -none");
        ctx.session.disableReset();
        return "none";
    }
    bool activeLow = true;
    if (args.size() == 2) {
        const std::string_view polarity = args[1];
        activeLow = polarity == "-active_low" || polarity == "-active-low";
        if (!activeLow && polarity != "-active_high" && polarity != "-active-high") {
            throw std::runtime_error("unknown option '" + std::string(polarity) +
                                     "' for set_reset (expected -active_low or -active_high)");
        }
    }
    ctx.session.setReset(std::string(args[0]), activeLow);
    const ResetConfig& reset = *ctx.session.convertOptions().reset;
    return (reset.activeLow ? "!" : "") + reset.signal;
}

} // namespace

void registerDesignCommands(TclCommandList& cmds) {
    const auto add = [&](std::string_view name, std::string usage, size_t minArgs, size_t maxArgs,
                         SimpleCommand::Body body) {
        cmds.push_back(std::make_unique<SimpleCommand>(name, std::move(usage), minArgs, maxArgs,
                                                       std::move(body)));
    };

    cmds.push_back(std::make_unique<ReadCommand>());
    add("elaborate", "elaborate [-top MODULE] [-param NAME=VALUE]...", 0,
        SimpleCommand::kAnyNumber, elaborate);
    add("set_top", "set_top <module>", 1, 1, [](TclCommandContext& ctx, const TclArgs& args) {
        ctx.session.setTop(std::string(args[0]));
        return std::string(args[0]);
    });
    add("set_param", "set_param <name> <value>", 2, 2,
        [](TclCommandContext& ctx, const TclArgs& args) {
            ctx.session.setParam(std::string(args[0]), std::string(args[1]));
            return std::string(args[0]) + "=" + std::string(args[1]);
        });
    add("clear_params", "clear_params", 0, 0, [](TclCommandContext& ctx, const TclArgs&) {
        ctx.session.clearParams();
        return std::string();
    });
    add("add_define", "add_define <MACRO[=VALUE]>", 1, 1,
        [](TclCommandContext& ctx, const TclArgs& args) {
            ctx.session.addDefine(std::string(args[0]));
            return std::string(args[0]);
        });
    add("add_include", "add_include <dir>", 1, 1, [](TclCommandContext& ctx, const TclArgs& args) {
        ctx.session.addIncludeDir(std::string(args[0]));
        return std::string(args[0]);
    });
    add("set_reset", "set_reset <signal> [-active_low | -active_high] | -none", 1, 2, setReset);
    add("clear_reset", "clear_reset", 0, 0, [](TclCommandContext& ctx, const TclArgs&) {
        ctx.session.clearReset();
        return std::string();
    });
}

} // namespace formalrnm::tcl

#endif // FORMALRNM_HAS_TCL
