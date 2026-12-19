// SPDX-License-Identifier: MIT
// Prover configuration, conversion, verification, and waveform export Tcl commands.
#include "tcl_commands.hpp"

#ifdef FORMALRNM_HAS_TCL

#include <optional>
#include <string>

namespace formalrnm::detail {

namespace {

class SetDepthCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"set_depth"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        if (objc != 2)
            return setError(ip, "usage: set_depth <N>");
        uint32_t d = parsePositiveUint(objView(objv[1]), "depth");
        ctx.session.setDepth(d);
        Tcl_SetObjResult(ip, Tcl_NewIntObj(static_cast<int>(d)));
        return TCL_OK;
    }
};

class SetEngineCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"set_engine"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        if (objc != 2)
            return setError(ip, "usage: set_engine <bmc|kinduction>");
        Engine eng = parseEngineName(objView(objv[1]));
        ctx.session.setEngine(eng);
        return setStringResult(ip, toString(eng));
    }
};

class SetCoiCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"set_coi"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        if (objc != 2)
            return setError(ip, "usage: set_coi <bool>");
        int flag = 0;
        if (Tcl_GetBooleanFromObj(ip, objv[1], &flag) != TCL_OK)
            return TCL_ERROR;
        ctx.session.setEnableCoi(flag != 0);
        Tcl_SetObjResult(ip, Tcl_NewBooleanObj(flag));
        return TCL_OK;
    }
};

class SelectPropertyCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"select_property"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        if (objc != 2)
            return setError(ip, "usage: select_property <name>");
        std::string prop(objView(objv[1]));
        ctx.session.selectProperty(prop);
        return setStringResult(ip, prop);
    }
};

class ClearPropertyCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"clear_property"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const /*objv*/[],
                TclCommandContext& ctx) override {
        if (objc != 1)
            return setError(ip, "usage: clear_property");
        ctx.session.clearPropertySelection();
        return TCL_OK;
    }
};

class SetShowMonitorsCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"set_show_monitors"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        if (objc != 2)
            return setError(ip, "usage: set_show_monitors <bool>");
        int flag = 0;
        if (Tcl_GetBooleanFromObj(ip, objv[1], &flag) != TCL_OK)
            return TCL_ERROR;
        ctx.session.setShowMonitors(flag != 0);
        Tcl_SetObjResult(ip, Tcl_NewBooleanObj(flag));
        return TCL_OK;
    }
};

class ConvertCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"convert"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const /*objv*/[],
                TclCommandContext& ctx) override {
        if (objc != 1)
            return setError(ip, "usage: convert");
        const auto& ts = ctx.session.convert();
        Tcl_SetObjResult(ip, Tcl_NewIntObj(static_cast<int>(ts.signals.size())));
        return TCL_OK;
    }
};

class DumpIrCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"dump_ir"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const /*objv*/[],
                TclCommandContext& ctx) override {
        if (objc != 1)
            return setError(ip, "usage: dump_ir");
        const auto& ts = ctx.session.convert();
        std::string text = ir::dump(ts);
        ctx.out << text;
        return setStringResult(ip, text);
    }
};

class ProveCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"prove"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        std::optional<std::string> vcdPath;
        for (int i = 1; i < objc; ++i) {
            auto arg = objView(objv[i]);
            if (arg == "-depth") {
                if (++i >= objc)
                    return setError(ip, "missing value for -depth");
                ctx.session.setDepth(parsePositiveUint(objView(objv[i]), "depth"));
            } else if (arg == "-property") {
                if (++i >= objc)
                    return setError(ip, "missing value for -property");
                ctx.session.selectProperty(std::string(objView(objv[i])));
            } else if (arg == "-engine") {
                if (++i >= objc)
                    return setError(ip, "missing value for -engine");
                ctx.session.setEngine(parseEngineName(objView(objv[i])));
            } else if (arg == "-no_coi") {
                ctx.session.setEnableCoi(false);
            } else if (arg == "-vcd") {
                if (++i >= objc)
                    return setError(ip, "missing value for -vcd");
                vcdPath = std::string(objView(objv[i]));
            } else if (arg == "-show_monitors") {
                ctx.session.setShowMonitors(true);
            } else {
                return setError(ip, "unknown option '" + std::string(arg) +
                                        "' for prove (expected -depth, -property, -engine, "
                                        "-no_coi, -vcd, -show_monitors)");
            }
        }

        const auto& report = ctx.session.prove();
        if (const auto* ts = ctx.session.transitionSystem())
            ctx.out << formatReport(*ts, report, ctx.session.bmcOptions().showMonitors);

        if (vcdPath) {
            if (ctx.session.writeVcd(*vcdPath))
                ctx.out << "Wrote counterexample VCD to " << *vcdPath << '\n';
        }

        if (!report.allPassed())
            return setStringResult(ip, "FAIL");
        if (!report.results.empty() && report.allProven())
            return setStringResult(ip, "PROVEN");
        return setStringResult(ip, "PASS");
    }
};

class WriteVcdCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"write_vcd"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        if (objc < 2)
            return setError(ip, "usage: write_vcd <path> [-property P]");
        std::string path(objView(objv[1]));
        std::optional<std::string> prop;
        for (int i = 2; i < objc; ++i) {
            auto arg = objView(objv[i]);
            if (arg == "-property") {
                if (++i >= objc)
                    return setError(ip, "missing value for -property");
                prop = std::string(objView(objv[i]));
            } else {
                return setError(ip, "usage: write_vcd <path> [-property P]");
            }
        }

        bool written = ctx.session.writeVcd(path, prop);
        Tcl_SetObjResult(ip, Tcl_NewBooleanObj(written ? 1 : 0));
        return TCL_OK;
    }
};

} // namespace

void registerProverCommands(TclCommandList& cmds) {
    cmds.push_back(std::make_unique<SetDepthCommand>());
    cmds.push_back(std::make_unique<SetEngineCommand>());
    cmds.push_back(std::make_unique<SetCoiCommand>());
    cmds.push_back(std::make_unique<SelectPropertyCommand>());
    cmds.push_back(std::make_unique<ClearPropertyCommand>());
    cmds.push_back(std::make_unique<SetShowMonitorsCommand>());
    cmds.push_back(std::make_unique<ConvertCommand>());
    cmds.push_back(std::make_unique<DumpIrCommand>());
    cmds.push_back(std::make_unique<ProveCommand>());
    cmds.push_back(std::make_unique<WriteVcdCommand>());
}

} // namespace formalrnm::detail

#endif // FORMALRNM_HAS_TCL
