// SPDX-License-Identifier: MIT
// Command pattern base class for FormalRNM Tcl commands.
#pragma once

#ifdef FORMALRNM_HAS_TCL

#include "tcl_helpers.hpp"

#include <string_view>
#include <vector>

namespace formalrnm::detail {

class TclCommand {
public:
    virtual ~TclCommand() = default;

    /// Primary command name and any aliases (e.g. {"read", "read_sv", "analyze"}).
    virtual std::vector<std::string_view> names() const = 0;

    /// Executes the command against `ctx`, returning TCL_OK or TCL_ERROR.
    virtual int execute(Tcl_Interp* interp, int objc, Tcl_Obj* const objv[],
                        TclCommandContext& ctx) = 0;
};

} // namespace formalrnm::detail

#endif // FORMALRNM_HAS_TCL
