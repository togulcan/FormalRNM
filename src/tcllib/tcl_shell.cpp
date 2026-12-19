// SPDX-License-Identifier: MIT
#include "tcl_shell.hpp"

#include <slang/ast/symbols/InstanceSymbols.h>

#include <charconv>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#ifdef FORMALRNM_HAS_TCL
#include <tcl.h>
#if TCL_MAJOR_VERSION < 9
using TclSize = int;
#else
using TclSize = Tcl_Size;
#endif
#endif

namespace formalrnm {

#ifdef FORMALRNM_HAS_TCL

namespace {

std::string_view objView(Tcl_Obj* obj) {
    TclSize len = 0;
    const char* s = Tcl_GetStringFromObj(obj, &len);
    return {s ? s : "", static_cast<size_t>(len)};
}

int setError(Tcl_Interp* interp, const std::string& msg) {
    Tcl_SetObjResult(interp, Tcl_NewStringObj(msg.c_str(), static_cast<TclSize>(msg.size())));
    return TCL_ERROR;
}

int setStringResult(Tcl_Interp* interp, const std::string& msg) {
    Tcl_SetObjResult(interp, Tcl_NewStringObj(msg.c_str(), static_cast<TclSize>(msg.size())));
    return TCL_OK;
}

uint32_t parsePositiveUint(std::string_view s, const char* what) {
    uint64_t val = 0;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), val);
    if (ec != std::errc{} || ptr != s.data() + s.size() || val == 0 || val > 100000) {
        throw std::runtime_error(std::string("invalid ") + what + ": '" + std::string(s) +
                                 "' (expected positive integer)");
    }
    return static_cast<uint32_t>(val);
}

const char* stateToString(Session::State st) {
    switch (st) {
        case Session::State::Empty: return "empty";
        case Session::State::Elaborated: return "elaborated";
        case Session::State::Lowered: return "lowered";
        case Session::State::Proved: return "proved";
    }
    return "unknown";
}

void printTclHelp(std::ostream& out) {
    out << "FormalRNM Tcl commands:\n"
        << "  read [-define M[=V]]... [-incdir DIR]... <file.sv>...\n"
        << "      Stage SystemVerilog sources (aliases: read_sv, analyze)\n"
        << "  elaborate [-top MODULE] [-param NAME=VALUE]...\n"
        << "      Elaborate staged sources with -DFORMAL (returns top module name)\n"
        << "  set_top <module>          Select top-level module\n"
        << "  set_param <name> <value>  Override top-level SV parameter (-G name=value)\n"
        << "  clear_params              Clear parameter overrides\n"
        << "  add_define <M[=V]>        Add preprocessor macro\n"
        << "  add_include <dir>         Add include search directory\n"
        << "  set_depth <N>             Set BMC unrolling depth / max k (preserves elaboration)\n"
        << "  set_engine <bmc|kinduction> Select verification engine\n"
        << "  set_coi <bool>            Enable/disable Cone-of-Influence pruning\n"
        << "  select_property <name>    Restrict prove to one assertion\n"
        << "  clear_property            Prove all assertions\n"
        << "  set_show_monitors <bool>  Include internal monitors in traces/VCD\n"
        << "  lower                     Lower elaborated AST into IR (returns signal count)\n"
        << "  dump_ir                   Print and return the lowered IR\n"
        << "  prove [-depth N] [-property P] [-engine E] [-vcd FILE] [-show_monitors]\n"
        << "      Run verification and print results (returns PROVEN, PASS, or FAIL)\n"
        << "  write_vcd <path> [-property P]\n"
        << "      Write counterexample trace to VCD (returns 1 if written, 0 otherwise)\n"
        << "  get_state                 Return session state (empty|elaborated|lowered|proved)\n"
        << "  get_top                   Return elaborated top module name\n"
        << "  reset                     Clear session state and staged files\n"
        << "  help                      Show this command summary\n"
        << "  quit / exit               Exit interactive shell\n";
}

} // namespace

struct TclShell::Impl {
    Tcl_Interp* interp = nullptr;
    Session* session = nullptr;
    std::ostream* out = nullptr;
    std::ostream* err = nullptr;
    bool exitRequested = false;

    explicit Impl(Session& s, std::ostream& o, std::ostream& e) :
        session(&s), out(&o), err(&e) {
        interp = Tcl_CreateInterp();
        if (!interp)
            throw std::runtime_error("failed to create Tcl interpreter");

        // Initialize standard Tcl runtime if available; ignore missing init.tcl
        // in minimal/relocated environments so embedded scripts still work.
        (void)Tcl_Init(interp);

        // Preserve Tcl's built-in channel `read` under `::tcl::read` before
        // registering FormalRNM's `read` command.
        (void)Tcl_Eval(interp, "namespace eval ::tcl {}; if {[llength [info commands ::read]]} "
                               "{rename ::read ::tcl::read}");

        registerCommands();
    }

    ~Impl() {
        if (interp)
            Tcl_DeleteInterp(interp);
    }

    template <auto Fn>
    void addCmd(const char* name) {
        Tcl_CreateObjCommand(
            interp, name,
            [](ClientData cd, Tcl_Interp* ip, int objc, Tcl_Obj* const objv[]) -> int {
                auto* self = static_cast<Impl*>(cd);
                try {
                    return (self->*Fn)(ip, objc, objv);
                } catch (const std::exception& ex) {
                    return setError(ip, ex.what());
                }
            },
            this, nullptr);
    }

    void registerCommands() {
        addCmd<&Impl::cmdRead>("read");
        addCmd<&Impl::cmdRead>("read_sv");
        addCmd<&Impl::cmdRead>("analyze");
        addCmd<&Impl::cmdElaborate>("elaborate");
        addCmd<&Impl::cmdSetTop>("set_top");
        addCmd<&Impl::cmdSetParam>("set_param");
        addCmd<&Impl::cmdClearParams>("clear_params");
        addCmd<&Impl::cmdAddDefine>("add_define");
        addCmd<&Impl::cmdAddInclude>("add_include");
        addCmd<&Impl::cmdSetDepth>("set_depth");
        addCmd<&Impl::cmdSetEngine>("set_engine");
        addCmd<&Impl::cmdSetCoi>("set_coi");
        addCmd<&Impl::cmdSelectProperty>("select_property");
        addCmd<&Impl::cmdClearProperty>("clear_property");
        addCmd<&Impl::cmdSetShowMonitors>("set_show_monitors");
        addCmd<&Impl::cmdLower>("lower");
        addCmd<&Impl::cmdDumpIr>("dump_ir");
        addCmd<&Impl::cmdProve>("prove");
        addCmd<&Impl::cmdWriteVcd>("write_vcd");
        addCmd<&Impl::cmdGetState>("get_state");
        addCmd<&Impl::cmdGetTop>("get_top");
        addCmd<&Impl::cmdReset>("reset");
        addCmd<&Impl::cmdHelp>("help");
        addCmd<&Impl::cmdQuit>("quit");
    }

    // read [-define M[=V]]... [-incdir DIR]... <file.sv>...
    int cmdRead(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[]) {
        if (objc < 2)
            return setError(ip, "usage: read [-define M[=V]]... [-incdir DIR]... <file.sv>...");

        std::vector<std::string> files;
        for (int i = 1; i < objc; ++i) {
            auto arg = objView(objv[i]);
            if (arg == "-define" || arg == "-D") {
                if (++i >= objc)
                    return setError(ip, "missing value for " + std::string(arg));
                session->addDefine(std::string(objView(objv[i])));
            } else if (arg.starts_with("-D") && arg.size() > 2) {
                session->addDefine(std::string(arg.substr(2)));
            } else if (arg == "-incdir" || arg == "-I") {
                if (++i >= objc)
                    return setError(ip, "missing value for " + std::string(arg));
                session->addIncludeDir(std::string(objView(objv[i])));
            } else if (arg.starts_with("-I") && arg.size() > 2) {
                session->addIncludeDir(std::string(arg.substr(2)));
            } else if (arg.starts_with("-")) {
                return setError(ip, "unknown option '" + std::string(arg) + "' for read");
            } else {
                files.emplace_back(arg);
            }
        }

        if (files.empty())
            return setError(ip, "read requires at least one SystemVerilog file");

        session->readFiles(std::move(files));

        Tcl_Obj* listObj = Tcl_NewListObj(0, nullptr);
        for (const auto& f : session->frontendOptions().files) {
            Tcl_ListObjAppendElement(ip, listObj,
                                     Tcl_NewStringObj(f.c_str(), static_cast<TclSize>(f.size())));
        }
        Tcl_SetObjResult(ip, listObj);
        return TCL_OK;
    }

    // elaborate [-top MODULE] [-param NAME=VALUE]...
    int cmdElaborate(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[]) {
        for (int i = 1; i < objc; ++i) {
            auto arg = objView(objv[i]);
            if (arg == "-top") {
                if (++i >= objc)
                    return setError(ip, "missing value for -top");
                session->setTop(std::string(objView(objv[i])));
            } else if (arg == "-param" || arg == "-G") {
                if (++i >= objc)
                    return setError(ip, "missing NAME=VALUE for " + std::string(arg));
                auto spec = objView(objv[i]);
                auto eq = spec.find('=');
                if (eq == std::string_view::npos || eq == 0 || eq + 1 >= spec.size())
                    return setError(ip, "invalid parameter override '" + std::string(spec) +
                                            "' (expected NAME=VALUE)");
                session->setParam(std::string(spec.substr(0, eq)),
                                  std::string(spec.substr(eq + 1)));
            } else {
                return setError(ip, "usage: elaborate [-top MODULE] [-param NAME=VALUE]...");
            }
        }

        if (!session->elaborate()) {
            const auto& diag = session->lastDiagnostics();
            if (!diag.empty())
                *err << diag;
            return setError(ip, diag.empty() ? "elaboration failed" : diag);
        }

        if (!session->lastDiagnostics().empty())
            *err << session->lastDiagnostics();

        std::string topName(session->design()->top().name);
        *out << "Elaborated top module: " << topName << '\n';
        return setStringResult(ip, topName);
    }

    int cmdSetTop(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[]) {
        if (objc != 2)
            return setError(ip, "usage: set_top <module>");
        std::string top(objView(objv[1]));
        session->setTop(top);
        return setStringResult(ip, top);
    }

    int cmdSetParam(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[]) {
        if (objc != 3)
            return setError(ip, "usage: set_param <name> <value>");
        std::string name(objView(objv[1]));
        std::string val(objView(objv[2]));
        session->setParam(name, val);
        return setStringResult(ip, name + "=" + val);
    }

    int cmdClearParams(Tcl_Interp* ip, int objc, Tcl_Obj* const /*objv*/[]) {
        if (objc != 1)
            return setError(ip, "usage: clear_params");
        session->clearParams();
        return TCL_OK;
    }

    int cmdAddDefine(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[]) {
        if (objc != 2)
            return setError(ip, "usage: add_define <MACRO[=VALUE]>");
        std::string def(objView(objv[1]));
        session->addDefine(def);
        return setStringResult(ip, def);
    }

    int cmdAddInclude(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[]) {
        if (objc != 2)
            return setError(ip, "usage: add_include <dir>");
        std::string dir(objView(objv[1]));
        session->addIncludeDir(dir);
        return setStringResult(ip, dir);
    }

    int cmdSetDepth(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[]) {
        if (objc != 2)
            return setError(ip, "usage: set_depth <N>");
        uint32_t d = parsePositiveUint(objView(objv[1]), "depth");
        session->setDepth(d);
        Tcl_SetObjResult(ip, Tcl_NewIntObj(static_cast<int>(d)));
        return TCL_OK;
    }

    static Engine parseEngineName(std::string_view s) {
        if (s == "bmc")
            return Engine::Bmc;
        if (s == "kinduction" || s == "k-induction" || s == "ind")
            return Engine::KInduction;
        throw std::runtime_error("unknown engine '" + std::string(s) +
                                 "' (expected 'bmc' or 'kinduction')");
    }

    int cmdSetEngine(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[]) {
        if (objc != 2)
            return setError(ip, "usage: set_engine <bmc|kinduction>");
        Engine eng = parseEngineName(objView(objv[1]));
        session->setEngine(eng);
        return setStringResult(ip, toString(eng));
    }

    int cmdSetCoi(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[]) {
        if (objc != 2)
            return setError(ip, "usage: set_coi <bool>");
        int flag = 0;
        if (Tcl_GetBooleanFromObj(ip, objv[1], &flag) != TCL_OK)
            return TCL_ERROR;
        session->setEnableCoi(flag != 0);
        Tcl_SetObjResult(ip, Tcl_NewBooleanObj(flag));
        return TCL_OK;
    }

    int cmdSelectProperty(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[]) {
        if (objc != 2)
            return setError(ip, "usage: select_property <name>");
        std::string prop(objView(objv[1]));
        session->selectProperty(prop);
        return setStringResult(ip, prop);
    }

    int cmdClearProperty(Tcl_Interp* ip, int objc, Tcl_Obj* const /*objv*/[]) {
        if (objc != 1)
            return setError(ip, "usage: clear_property");
        session->clearPropertySelection();
        return TCL_OK;
    }

    int cmdSetShowMonitors(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[]) {
        if (objc != 2)
            return setError(ip, "usage: set_show_monitors <bool>");
        int flag = 0;
        if (Tcl_GetBooleanFromObj(ip, objv[1], &flag) != TCL_OK)
            return TCL_ERROR;
        session->setShowMonitors(flag != 0);
        Tcl_SetObjResult(ip, Tcl_NewBooleanObj(flag));
        return TCL_OK;
    }

    int cmdLower(Tcl_Interp* ip, int objc, Tcl_Obj* const /*objv*/[]) {
        if (objc != 1)
            return setError(ip, "usage: lower");
        const auto& ts = session->lower();
        Tcl_SetObjResult(ip, Tcl_NewIntObj(static_cast<int>(ts.signals.size())));
        return TCL_OK;
    }

    int cmdDumpIr(Tcl_Interp* ip, int objc, Tcl_Obj* const /*objv*/[]) {
        if (objc != 1)
            return setError(ip, "usage: dump_ir");
        const auto& ts = session->lower();
        std::string text = ir::dump(ts);
        *out << text;
        return setStringResult(ip, text);
    }

    // prove [-depth N] [-property P] [-engine bmc|kinduction] [-no_coi] [-vcd FILE] [-show_monitors]
    int cmdProve(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[]) {
        std::optional<std::string> vcdPath;
        for (int i = 1; i < objc; ++i) {
            auto arg = objView(objv[i]);
            if (arg == "-depth") {
                if (++i >= objc)
                    return setError(ip, "missing value for -depth");
                session->setDepth(parsePositiveUint(objView(objv[i]), "depth"));
            } else if (arg == "-property") {
                if (++i >= objc)
                    return setError(ip, "missing value for -property");
                session->selectProperty(std::string(objView(objv[i])));
            } else if (arg == "-engine") {
                if (++i >= objc)
                    return setError(ip, "missing value for -engine");
                session->setEngine(parseEngineName(objView(objv[i])));
            } else if (arg == "-no_coi") {
                session->setEnableCoi(false);
            } else if (arg == "-vcd") {
                if (++i >= objc)
                    return setError(ip, "missing value for -vcd");
                vcdPath = std::string(objView(objv[i]));
            } else if (arg == "-show_monitors") {
                session->setShowMonitors(true);
            } else {
                return setError(
                    ip, "unknown option '" + std::string(arg) +
                            "' for prove (expected -depth, -property, -engine, -no_coi, -vcd, -show_monitors)");
            }
        }

        const auto& report = session->prove();
        if (const auto* ts = session->transitionSystem())
            *out << formatReport(*ts, report, session->bmcOptions().showMonitors);

        if (vcdPath) {
            if (session->writeVcd(*vcdPath))
                *out << "Wrote counterexample VCD to " << *vcdPath << '\n';
        }

        if (!report.allPassed())
            return setStringResult(ip, "FAIL");
        if (!report.results.empty() && report.allProven())
            return setStringResult(ip, "PROVEN");
        return setStringResult(ip, "PASS");
    }

    // write_vcd <path> [-property P]
    int cmdWriteVcd(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[]) {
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

        bool written = session->writeVcd(path, prop);
        Tcl_SetObjResult(ip, Tcl_NewBooleanObj(written ? 1 : 0));
        return TCL_OK;
    }

    int cmdGetState(Tcl_Interp* ip, int objc, Tcl_Obj* const /*objv*/[]) {
        if (objc != 1)
            return setError(ip, "usage: get_state");
        return setStringResult(ip, stateToString(session->state()));
    }

    int cmdGetTop(Tcl_Interp* ip, int objc, Tcl_Obj* const /*objv*/[]) {
        if (objc != 1)
            return setError(ip, "usage: get_top");
        if (!session->design())
            return setStringResult(ip, "");
        return setStringResult(ip, std::string(session->design()->top().name));
    }

    int cmdReset(Tcl_Interp* ip, int objc, Tcl_Obj* const /*objv*/[]) {
        if (objc != 1)
            return setError(ip, "usage: reset");
        session->reset();
        return TCL_OK;
    }

    int cmdHelp(Tcl_Interp* ip, int objc, Tcl_Obj* const /*objv*/[]) {
        if (objc != 1)
            return setError(ip, "usage: help");
        printTclHelp(*out);
        return TCL_OK;
    }

    int cmdQuit(Tcl_Interp* ip, int objc, Tcl_Obj* const /*objv*/[]) {
        if (objc != 1)
            return setError(ip, "usage: quit");
        exitRequested = true;
        return TCL_OK;
    }
};

TclShell::TclShell(std::ostream& out, std::ostream& err) :
    impl_(std::make_unique<Impl>(session_, out, err)), out_(out), err_(err) {}

TclShell::~TclShell() = default;

bool TclShell::eval(std::string_view script) {
    int rc = Tcl_EvalEx(impl_->interp, script.data(), static_cast<TclSize>(script.size()), 0);
    lastResult_ = Tcl_GetStringResult(impl_->interp);
    if (rc != TCL_OK)
        return false;
    return true;
}

bool TclShell::evalFile(const std::string& path) {
    if (!std::filesystem::exists(path)) {
        lastResult_ = "unable to open Tcl script: " + path;
        return false;
    }

    // Provide `$script_dir` so scripts can reference files relative to themselves.
    auto dir = std::filesystem::weakly_canonical(path).parent_path().string();
    Tcl_SetVar(impl_->interp, "script_dir", dir.c_str(), TCL_GLOBAL_ONLY);

    int rc = Tcl_EvalFile(impl_->interp, path.c_str());
    lastResult_ = Tcl_GetStringResult(impl_->interp);
    return rc == TCL_OK;
}

int TclShell::runRepl(std::istream& in, const std::string& prompt) {
    std::string buffer;
    std::string line;

    while (!impl_->exitRequested) {
        if (!prompt.empty())
            out_ << (buffer.empty() ? prompt : "... ") << std::flush;

        if (!std::getline(in, line))
            break;

        buffer += line;
        buffer.push_back('\n');

        if (!Tcl_CommandComplete(buffer.c_str()))
            continue;

        // Trim blank lines
        auto first = buffer.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) {
            buffer.clear();
            continue;
        }

        // Intercept `exit` in REPL so we don't terminate the host process abruptly.
        std::string_view trimmed(buffer.data() + first, buffer.size() - first);
        if (trimmed == "exit\n" || trimmed == "quit\n") {
            buffer.clear();
            break;
        }

        if (!eval(buffer)) {
            err_ << "error: " << lastResult_ << '\n';
        } else if (!lastResult_.empty()) {
            out_ << lastResult_ << '\n';
        }
        buffer.clear();
    }

    return 0;
}

#else // !FORMALRNM_HAS_TCL

struct TclShell::Impl {};

TclShell::TclShell(std::ostream& out, std::ostream& err) :
    impl_(std::make_unique<Impl>()), out_(out), err_(err) {}

TclShell::~TclShell() = default;

bool TclShell::eval(std::string_view /*script*/) {
    lastResult_ = "FormalRNM was built without Tcl support (-DFORMALRNM_ENABLE_TCL=ON)";
    return false;
}

bool TclShell::evalFile(const std::string& /*path*/) {
    lastResult_ = "FormalRNM was built without Tcl support (-DFORMALRNM_ENABLE_TCL=ON)";
    return false;
}

int TclShell::runRepl(std::istream& /*in*/, const std::string& /*prompt*/) {
    err_ << "error: FormalRNM was built without Tcl support (-DFORMALRNM_ENABLE_TCL=ON)\n";
    return 2;
}

#endif

} // namespace formalrnm
