// SPDX-License-Identifier: MIT
#include "tcl_shell.hpp"

#include "tcl_commands.hpp"

#include <deque>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

namespace formalrnm {

#ifdef FORMALRNM_HAS_TCL

struct TclShell::Impl {
    struct BoundCommand {
        tcl::TclCommand* cmd = nullptr;
        tcl::TclCommandContext* ctx = nullptr;
    };

    Tcl_Interp* interp = nullptr;
    bool exitRequested = false;
    tcl::TclCommandContext ctx;
    tcl::TclCommandList commands;
    std::deque<BoundCommand> bindings; // pointer-stable ClientData storage

    explicit Impl(Session& s, std::ostream& o, std::ostream& e) : ctx{s, o, e, exitRequested} {
        interp = Tcl_CreateInterp();
        if (!interp)
            throw std::runtime_error("failed to create Tcl interpreter");

        // Initialize standard Tcl runtime if available; ignore missing init.tcl
        // in minimal/relocated environments so embedded scripts still work.
        (void)Tcl_Init(interp);

        // Preserve Tcl's built-in channel `read` under `::tcl::read` before
        // registering FormalRNM's `read` command (which transparently forwards
        // open Tcl channels and `-nonewline` back to `::tcl::read`), and create
        // the `::frnm` namespace for conflict-free qualified access (`frnm::read`, etc.).
        (void)Tcl_Eval(interp, "namespace eval ::tcl {}; namespace eval ::frnm {}; "
                               "if {[llength [info commands ::read]]} "
                               "{rename ::read ::tcl::read}");

        tcl::registerDesignCommands(commands);
        tcl::registerOptionCommands(commands);
        tcl::registerCheckCommands(commands);
        tcl::registerExportCommands(commands);
        tcl::registerUtilityCommands(commands);

        for (auto& cmd : commands) {
            for (std::string_view name : cmd->names()) {
                bindings.push_back({cmd.get(), &ctx});
                auto* boundPtr = &bindings.back();
                std::string globalName(name);
                Tcl_CreateObjCommand(interp, globalName.c_str(), &Impl::dispatch, boundPtr,
                                     nullptr);
                std::string nsName = "::frnm::" + globalName;
                Tcl_CreateObjCommand(interp, nsName.c_str(), &Impl::dispatch, boundPtr, nullptr);
            }
        }
    }

    ~Impl() {
        if (interp)
            Tcl_DeleteInterp(interp);
    }

    struct FlushAtExit {
        std::ostream& out;
        ~FlushAtExit() { out.flush(); }
    };

    static int dispatch(ClientData cd, Tcl_Interp* ip, int objc, Tcl_Obj* const objv[]) {
        auto* bound = static_cast<BoundCommand*>(cd);
        // `puts` has its own buffer. Flushing both keeps the output in order in a file or pipe.
        if (Tcl_Channel channel = Tcl_GetStdChannel(TCL_STDOUT))
            (void)Tcl_Flush(channel);
        const FlushAtExit flush{bound->ctx->out};
        try {
            return bound->cmd->execute(ip, objc, objv, *bound->ctx);
        } catch (const std::exception& ex) {
            return tcl::setError(ip, ex.what());
        }
    }
};

TclShell::TclShell(std::ostream& out, std::ostream& err) :
    impl_(std::make_unique<Impl>(session_, out, err)), out_(out), err_(err) {}

TclShell::~TclShell() = default;

bool TclShell::eval(std::string_view script) {
    int rc = Tcl_EvalEx(impl_->interp, script.data(), static_cast<tcl::TclSize>(script.size()),
                        0);
    lastResult_ = Tcl_GetStringResult(impl_->interp);
    return rc == TCL_OK;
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
