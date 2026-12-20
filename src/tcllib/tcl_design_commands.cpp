// SPDX-License-Identifier: MIT
// Design ingestion and elaboration Tcl commands.
#include "tcl_commands.hpp"

#ifdef FORMALRNM_HAS_TCL

#include <slang/ast/symbols/InstanceSymbols.h>

#include <string>
#include <vector>

namespace formalrnm::tcl {

namespace {

class ReadCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override {
        return {"read", "read_sv", "analyze"};
    }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        // When invoked as bare `read`, preserve Tcl's built-in channel I/O:
        // forward `-nonewline` or any live Tcl channel handle to `::tcl::read`.
        auto invoked = objView(objv[0]);
        if ((invoked == "read" || invoked == "::read") && objc >= 2) {
            auto a1 = objView(objv[1]);
            bool isChannelIo = (a1 == "-nonewline");
            if (!isChannelIo && !a1.starts_with("-")) {
                std::string chanName(a1);
                if (Tcl_GetChannel(ip, chanName.c_str(), nullptr) != nullptr)
                    isChannelIo = true;
                else
                    Tcl_ResetResult(ip);
            }
            if (isChannelIo) {
                std::vector<Tcl_Obj*> fwd;
                fwd.reserve(static_cast<size_t>(objc));
                Tcl_Obj* cmdObj = Tcl_NewStringObj("::tcl::read", -1);
                Tcl_IncrRefCount(cmdObj);
                fwd.push_back(cmdObj);
                for (int i = 1; i < objc; ++i)
                    fwd.push_back(objv[i]);
                int rc = Tcl_EvalObjv(ip, objc, fwd.data(), 0);
                Tcl_DecrRefCount(cmdObj);
                return rc;
            }
        }

        if (objc < 2)
            return setError(ip, "usage: read_sv [-define M[=V]]... [-incdir DIR]... <file.sv>...");

        std::vector<std::string> files;
        for (int i = 1; i < objc; ++i) {
            auto arg = objView(objv[i]);
            if (arg == "-define" || arg == "-D") {
                if (++i >= objc)
                    return setError(ip, "missing value for " + std::string(arg));
                ctx.session.addDefine(std::string(objView(objv[i])));
            } else if (arg.starts_with("-D") && arg.size() > 2) {
                ctx.session.addDefine(std::string(arg.substr(2)));
            } else if (arg == "-incdir" || arg == "-I") {
                if (++i >= objc)
                    return setError(ip, "missing value for " + std::string(arg));
                ctx.session.addIncludeDir(std::string(objView(objv[i])));
            } else if (arg.starts_with("-I") && arg.size() > 2) {
                ctx.session.addIncludeDir(std::string(arg.substr(2)));
            } else if (arg.starts_with("-")) {
                return setError(ip, "unknown option '" + std::string(arg) + "' for read");
            } else {
                files.emplace_back(arg);
            }
        }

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
};

class ElaborateCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"elaborate"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        for (int i = 1; i < objc; ++i) {
            auto arg = objView(objv[i]);
            if (arg == "-top") {
                if (++i >= objc)
                    return setError(ip, "missing value for -top");
                ctx.session.setTop(std::string(objView(objv[i])));
            } else if (arg == "-param" || arg == "-G") {
                if (++i >= objc)
                    return setError(ip, "missing NAME=VALUE for " + std::string(arg));
                auto spec = objView(objv[i]);
                auto eq = spec.find('=');
                if (eq == std::string_view::npos || eq == 0 || eq + 1 >= spec.size()) {
                    return setError(ip, "invalid parameter override '" + std::string(spec) +
                                            "' (expected NAME=VALUE)");
                }
                ctx.session.setParam(std::string(spec.substr(0, eq)),
                                     std::string(spec.substr(eq + 1)));
            } else {
                return setError(ip, "usage: elaborate [-top MODULE] [-param NAME=VALUE]...");
            }
        }

        if (!ctx.session.elaborate()) {
            const auto& diag = ctx.session.lastDiagnostics();
            if (!diag.empty())
                ctx.err << diag;
            return setError(ip, diag.empty() ? "elaboration failed" : diag);
        }

        if (!ctx.session.lastDiagnostics().empty())
            ctx.err << ctx.session.lastDiagnostics();

        std::string topName(ctx.session.design()->top().name);
        ctx.out << "Elaborated top module: " << topName << '\n';
        return setStringResult(ip, topName);
    }
};

class SetTopCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"set_top"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        if (objc != 2)
            return setError(ip, "usage: set_top <module>");
        std::string top(objView(objv[1]));
        ctx.session.setTop(top);
        return setStringResult(ip, top);
    }
};

class SetParamCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"set_param"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        if (objc != 3)
            return setError(ip, "usage: set_param <name> <value>");
        std::string name(objView(objv[1]));
        std::string val(objView(objv[2]));
        ctx.session.setParam(name, val);
        return setStringResult(ip, name + "=" + val);
    }
};

class ClearParamsCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"clear_params"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const /*objv*/[],
                TclCommandContext& ctx) override {
        if (objc != 1)
            return setError(ip, "usage: clear_params");
        ctx.session.clearParams();
        return TCL_OK;
    }
};

class AddDefineCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"add_define"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        if (objc != 2)
            return setError(ip, "usage: add_define <MACRO[=VALUE]>");
        std::string def(objView(objv[1]));
        ctx.session.addDefine(def);
        return setStringResult(ip, def);
    }
};

class AddIncludeCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"add_include"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        if (objc != 2)
            return setError(ip, "usage: add_include <dir>");
        std::string dir(objView(objv[1]));
        ctx.session.addIncludeDir(dir);
        return setStringResult(ip, dir);
    }
};

class SetResetCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"set_reset"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        if (objc < 2 || objc > 3)
            return setError(ip, "usage: set_reset <signal> [-active_low | -active_high] | -none");
        auto first = objView(objv[1]);
        if (first == "-none") {
            if (objc != 2)
                return setError(ip, "usage: set_reset -none");
            ctx.session.disableReset();
            return setStringResult(ip, "none");
        }
        std::string sig(first);
        bool activeLow = true;
        if (objc == 3) {
            auto opt = objView(objv[2]);
            if (opt == "-active_low" || opt == "-active-low")
                activeLow = true;
            else if (opt == "-active_high" || opt == "-active-high")
                activeLow = false;
            else
                return setError(ip, "unknown option '" + std::string(opt) +
                                        "' for set_reset (expected -active_low or -active_high)");
        }
        ctx.session.setReset(sig, activeLow);
        const auto& cfg = *ctx.session.convertOptions().reset;
        return setStringResult(ip, (cfg.activeLow ? "!" : "") + cfg.signal);
    }
};

class ClearResetCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"clear_reset"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const /*objv*/[],
                TclCommandContext& ctx) override {
        if (objc != 1)
            return setError(ip, "usage: clear_reset");
        ctx.session.clearReset();
        return TCL_OK;
    }
};

} // namespace

void registerDesignCommands(TclCommandList& cmds) {
    cmds.push_back(std::make_unique<ReadCommand>());
    cmds.push_back(std::make_unique<ElaborateCommand>());
    cmds.push_back(std::make_unique<SetTopCommand>());
    cmds.push_back(std::make_unique<SetParamCommand>());
    cmds.push_back(std::make_unique<ClearParamsCommand>());
    cmds.push_back(std::make_unique<AddDefineCommand>());
    cmds.push_back(std::make_unique<AddIncludeCommand>());
    cmds.push_back(std::make_unique<SetResetCommand>());
    cmds.push_back(std::make_unique<ClearResetCommand>());
}

} // namespace formalrnm::tcl

#endif // FORMALRNM_HAS_TCL
