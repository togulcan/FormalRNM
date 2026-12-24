// SPDX-License-Identifier: MIT
#include "tcl_command.hpp"

#ifdef FORMALRNM_HAS_TCL

#include <utility>

namespace formalrnm::tcl {

SimpleCommand::SimpleCommand(std::string_view name, std::string usage, size_t minArgs,
                             size_t maxArgs, Body body) :
    name_(name), usage_(std::move(usage)), minArgs_(minArgs), maxArgs_(maxArgs),
    body_(std::move(body)) {}

int SimpleCommand::execute(Tcl_Interp* interp, int objc, Tcl_Obj* const objv[],
                           TclCommandContext& ctx) {
    const TclArgs args = toArgs(objc, objv);
    if (args.size() < minArgs_ || args.size() > maxArgs_)
        return setError(interp, "usage: " + usage_);
    return setStringResult(interp, body_(ctx, args));
}

} // namespace formalrnm::tcl

#endif // FORMALRNM_HAS_TCL
