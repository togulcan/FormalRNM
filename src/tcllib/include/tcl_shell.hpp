// SPDX-License-Identifier: MIT
//
// Tcl scripting & interactive REPL interface for FormalRNM.
//
// Wraps a standard libtcl interpreter bound to a stateful `formalrnm::Session`,
// registering EDA-style verification commands:
//
//   read [-define M[=V]]... [-incdir DIR]... <file.sv>...   (alias: analyze, read_sv)
//   elaborate [-top MODULE] [-param NAME=VALUE]...
//   set_top <module>
//   set_param <name> <value>
//   clear_params
//   add_define <M[=V]>
//   add_include <dir>
//   set_depth <N>
//   set_engine <bmc|kinduction|spacer>
//   set_coi <bool>
//   set_vacuity <bool>
//   set_strict_vacuity <bool>
//   select_property <name>
//   clear_property
//   set_show_trace <bool>
//   set_show_monitors <bool>
//   convert
//   dump_ir
//   check_assumes [-depth N]
//   check_vacuity [-depth N] [-property P]
//   prove [-depth N] [-property P] [-engine E] [-no_coi] [-no_vacuity] [-strict_vacuity] [-vcd FILE] [-show_trace] [-show_monitors]
//   write_vcd <path> [-property P]
//   get_state
//   get_top
//   reset
//   help
#pragma once

#include "session.hpp"

#include <iosfwd>
#include <memory>
#include <string>
#include <string_view>

namespace formalrnm {

class TclShell {
public:
    TclShell(std::ostream& out, std::ostream& err);
    ~TclShell();

    TclShell(const TclShell&) = delete;
    TclShell& operator=(const TclShell&) = delete;

    /// Evaluates a Tcl script string. Returns true on TCL_OK, false on TCL_ERROR.
    /// Result or error text is stored in `lastResult()`.
    bool eval(std::string_view script);

    /// Evaluates a `.tcl` script file. Sets `$script_dir` to the file's parent
    /// directory before evaluation so scripts can locate relative RTL files
    /// cleanly (e.g. `read $script_dir/uvlo_monitor.sv`).
    bool evalFile(const std::string& path);

    /// Runs an interactive Tcl REPL reading from `in` (supports multiline
    /// blocks via `Tcl_CommandComplete`). Stops on EOF, `exit`, or `quit`.
    int runRepl(std::istream& in, const std::string& prompt = "formalrnm> ");

    const std::string& lastResult() const { return lastResult_; }
    Session& session() { return session_; }
    const Session& session() const { return session_; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    Session session_;
    std::ostream& out_;
    std::ostream& err_;
    std::string lastResult_;
};

} // namespace formalrnm
