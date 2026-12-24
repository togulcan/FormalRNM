// SPDX-License-Identifier: MIT
// Prover configuration, conversion, verification, and waveform export Tcl commands.
#include "tcl_commands.hpp"

#ifdef FORMALRNM_HAS_TCL

#include "session_options.hpp"

#include <charconv>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace formalrnm::tcl {

namespace {

uint32_t parseNonNegUint32(std::string_view s, const char* name) {
    uint64_t val = 0;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), val);
    if (ec != std::errc{} || ptr != s.data() + s.size() || val > 86400000) {
        throw std::invalid_argument(std::string("invalid value for ") + name + ": '" +
                                    std::string(s) + "'");
    }
    return static_cast<uint32_t>(val);
}

uint64_t parseNonNegUint64(std::string_view s, const char* name) {
    uint64_t val = 0;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), val);
    if (ec != std::errc{} || ptr != s.data() + s.size()) {
        throw std::invalid_argument(std::string("invalid value for ") + name + ": '" +
                                    std::string(s) + "'");
    }
    return val;
}

/// Generic Tcl setter generated directly from `SessionOptionSpec`, preventing
/// command drift between Tcl, Session, and Python.
class SessionOptionCommand final : public TclCommand {
public:
    explicit SessionOptionCommand(const SessionOptionSpec& spec) : spec_(spec) {}

    std::vector<std::string_view> names() const override {
        if (spec_.tclAlias.empty())
            return {spec_.tclCommand};
        return {spec_.tclCommand, spec_.tclAlias};
    }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        if (objc != 2) {
            return setError(ip, "usage: " + std::string(spec_.tclCommand) + " " +
                                    std::string(spec_.valueSyntax));
        }
        if (spec_.kind == OptionValueKind::Bool) {
            int flag = 0;
            if (Tcl_GetBooleanFromObj(ip, objv[1], &flag) != TCL_OK)
                return TCL_ERROR;
            spec_.set(ctx.session, flag != 0 ? "1" : "0");
            Tcl_SetObjResult(ip, Tcl_NewBooleanObj(flag));
            return TCL_OK;
        }
        spec_.set(ctx.session, objView(objv[1]));
        return setStringResult(ip, spec_.get(ctx.session));
    }

private:
    const SessionOptionSpec& spec_;
};

class SetOptionCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"set_option"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        if (objc != 3)
            return setError(ip, "usage: set_option <name> <value>");
        auto name = objView(objv[1]);
        ctx.session.setOption(name, objView(objv[2]));
        return setStringResult(ip, ctx.session.getOption(name));
    }
};

class GetOptionCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"get_option"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        if (objc != 2)
            return setError(ip, "usage: get_option <name>");
        return setStringResult(ip, ctx.session.getOption(objView(objv[1])));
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

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        bool doPrint = false;
        for (int i = 1; i < objc; ++i) {
            auto arg = objView(objv[i]);
            if (arg == "-print")
                doPrint = true;
            else
                return setError(ip, "usage: dump_ir [-print]");
        }
        const auto& ts = ctx.session.convert();
        std::string text = ir::dump(ts);
        if (doPrint)
            ctx.out << text;
        return setStringResult(ip, text);
    }
};

class CheckAssumesCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"check_assumes"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        for (int i = 1; i < objc; ++i) {
            auto arg = objView(objv[i]);
            if (arg == "-depth") {
                if (++i >= objc)
                    return setError(ip, "missing value for -depth");
                ctx.session.setDepth(parsePositiveUint(objView(objv[i]), "depth"));
            } else {
                return setError(ip, "usage: check_assumes [-depth N]");
            }
        }

        auto conflict = ctx.session.checkAssumptions();
        if (conflict) {
            ctx.out << "[UNSAT] Assumptions conflict at " << ctx.session.transitionSystem()->stepName() << ' '
                    << *conflict << '\n';
            return setStringResult(ip, "UNSAT");
        }
        ctx.out << "[OK] Assumptions consistent up to depth " << ctx.session.checkOptions().depth
                << '\n';
        return setStringResult(ip, "OK");
    }
};

class CheckVacuityCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"check_vacuity"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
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
            } else {
                return setError(ip, "usage: check_vacuity [-depth N] [-property P]");
            }
        }

        auto report = ctx.session.checkVacuity();
        if (const auto* ts = ctx.session.transitionSystem())
            ctx.out << formatVacuityReport(*ts, report, ctx.session.checkOptions().showMonitors);

        return setStringResult(ip, report.ok() ? "OK" : "VACUOUS");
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
            } else if (arg == "-no_vacuity") {
                ctx.session.setCheckVacuity(false);
            } else if (arg == "-strict_vacuity") {
                ctx.session.setStrictVacuity(true);
            } else if (arg == "-no_simple_path") {
                ctx.session.setSimplePath(false);
            } else if (arg == "-timeout" || arg == "-timeout_ms") {
                if (++i >= objc)
                    return setError(ip, "missing value for " + std::string(arg));
                ctx.session.setTimeoutMs(parseNonNegUint32(objView(objv[i]), "timeout"));
            } else if (arg == "-rlimit") {
                if (++i >= objc)
                    return setError(ip, "missing value for -rlimit");
                ctx.session.setRlimit(parseNonNegUint64(objView(objv[i]), "rlimit"));
            } else if (arg == "-jobs") {
                if (++i >= objc)
                    return setError(ip, "missing value for -jobs");
                ctx.session.setJobs(parseNonNegUint32(objView(objv[i]), "jobs"));
            } else if (arg == "-vcd") {
                if (++i >= objc)
                    return setError(ip, "missing value for -vcd");
                vcdPath = std::string(objView(objv[i]));
            } else if (arg == "-show_monitors") {
                ctx.session.setShowMonitors(true);
            } else {
                return setError(
                    ip, "unknown option '" + std::string(arg) +
                            "' for prove (expected -depth, -property, -engine, -no_coi, "
                            "-no_vacuity, -strict_vacuity, -no_simple_path, -timeout, -rlimit, "
                            "-jobs, -vcd, -show_monitors)");
            }
        }

        const auto& report = ctx.session.prove();
        if (const auto* ts = ctx.session.transitionSystem())
            ctx.out << formatReport(*ts, report, ctx.session.checkOptions().showMonitors);

        if (vcdPath) {
            if (ctx.session.writeVcd(*vcdPath))
                ctx.out << "Wrote trace VCD to " << *vcdPath << '\n';
        }

        if (report.results.empty())
            return setStringResult(ip, "UNKNOWN");
        bool onlyCovers = true;
        bool anyFail = false;
        for (const auto& r : report.results) {
            if (!r.isCover())
                onlyCovers = false;
            if (r.status == CheckStatus::Fail)
                anyFail = true;
        }
        if (onlyCovers) {
            if (report.hasUnknown())
                return setStringResult(ip, "UNKNOWN");
            return setStringResult(ip, report.allPassed() ? "COVERED" : "UNREACHABLE");
        }

        if (anyFail)
            return setStringResult(ip, "FAIL");
        if (report.hasUnknown())
            return setStringResult(ip, "UNKNOWN");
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

class WriteSmtCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"write_smt2"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        if (objc < 2) {
            return setError(ip,
                            "usage: write_smt2 <path> [-format smt2|vmt|chc] [-depth N] "
                            "[-property P] [-no_coi] [-logic L] [-get_model]");
        }
        std::string path(objView(objv[1]));
        SmtExportOptions opts;
        opts.depth = ctx.session.checkOptions().depth;
        opts.enableCoi = ctx.session.checkOptions().enableCoi;
        opts.property = ctx.session.checkOptions().property;

        for (int i = 2; i < objc; ++i) {
            auto arg = objView(objv[i]);
            if (arg == "-format") {
                if (++i >= objc)
                    return setError(ip, "missing value for -format");
                opts.format = parseSmtFormat(objView(objv[i]));
            } else if (arg == "-depth") {
                if (++i >= objc)
                    return setError(ip, "missing value for -depth");
                opts.depth = parsePositiveUint(objView(objv[i]), "depth");
            } else if (arg == "-property") {
                if (++i >= objc)
                    return setError(ip, "missing value for -property");
                opts.property = std::string(objView(objv[i]));
            } else if (arg == "-no_coi") {
                opts.enableCoi = false;
            } else if (arg == "-logic") {
                if (++i >= objc)
                    return setError(ip, "missing value for -logic");
                opts.logic = std::string(objView(objv[i]));
            } else if (arg == "-get_model") {
                opts.includeGetModel = true;
            } else {
                return setError(ip,
                                "usage: write_smt2 <path> [-format smt2|vmt|chc] [-depth N] "
                                "[-property P] [-no_coi] [-logic L] [-get_model]");
            }
        }

        ctx.session.writeSmt(path, opts.format, opts.property, opts);
        return setStringResult(ip, path);
    }
};

class ExportSmtCommand final : public TclCommand {
public:
    std::vector<std::string_view> names() const override { return {"export_smt2"}; }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        SmtExportOptions opts;
        opts.depth = ctx.session.checkOptions().depth;
        opts.enableCoi = ctx.session.checkOptions().enableCoi;
        opts.property = ctx.session.checkOptions().property;
        bool doPrint = false;

        for (int i = 1; i < objc; ++i) {
            auto arg = objView(objv[i]);
            if (arg == "-format") {
                if (++i >= objc)
                    return setError(ip, "missing value for -format");
                opts.format = parseSmtFormat(objView(objv[i]));
            } else if (arg == "-depth") {
                if (++i >= objc)
                    return setError(ip, "missing value for -depth");
                opts.depth = parsePositiveUint(objView(objv[i]), "depth");
            } else if (arg == "-property") {
                if (++i >= objc)
                    return setError(ip, "missing value for -property");
                opts.property = std::string(objView(objv[i]));
            } else if (arg == "-no_coi") {
                opts.enableCoi = false;
            } else if (arg == "-logic") {
                if (++i >= objc)
                    return setError(ip, "missing value for -logic");
                opts.logic = std::string(objView(objv[i]));
            } else if (arg == "-get_model") {
                opts.includeGetModel = true;
            } else if (arg == "-print") {
                doPrint = true;
            } else {
                return setError(ip,
                                "usage: export_smt2 [-format smt2|vmt|chc] [-depth N] "
                                "[-property P] [-no_coi] [-logic L] [-get_model] [-print]");
            }
        }

        std::string text = ctx.session.exportSmt(opts.format, opts.property, opts);
        if (doPrint)
            ctx.out << text;
        return setStringResult(ip, text);
    }
};

} // namespace

void registerProverCommands(TclCommandList& cmds) {
    for (const auto& spec : sessionOptionSpecs())
        cmds.push_back(std::make_unique<SessionOptionCommand>(spec));
    cmds.push_back(std::make_unique<SetOptionCommand>());
    cmds.push_back(std::make_unique<GetOptionCommand>());
    cmds.push_back(std::make_unique<SelectPropertyCommand>());
    cmds.push_back(std::make_unique<ClearPropertyCommand>());
    cmds.push_back(std::make_unique<ConvertCommand>());
    cmds.push_back(std::make_unique<DumpIrCommand>());
    cmds.push_back(std::make_unique<CheckAssumesCommand>());
    cmds.push_back(std::make_unique<CheckVacuityCommand>());
    cmds.push_back(std::make_unique<ProveCommand>());
    cmds.push_back(std::make_unique<WriteVcdCommand>());
    cmds.push_back(std::make_unique<WriteSmtCommand>());
    cmds.push_back(std::make_unique<ExportSmtCommand>());
}

} // namespace formalrnm::tcl

#endif // FORMALRNM_HAS_TCL
