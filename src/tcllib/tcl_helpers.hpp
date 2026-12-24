// SPDX-License-Identifier: MIT
// Shared internal Tcl helpers and command execution context.
#pragma once

#ifdef FORMALRNM_HAS_TCL

#include "session.hpp"

#include <tcl.h>

#include <ostream>
#include <string>
#include <string_view>

namespace formalrnm::tcl {

#if TCL_MAJOR_VERSION < 9
using TclSize = int;
#else
using TclSize = Tcl_Size;
#endif

struct TclCommandContext {
    Session& session;
    std::ostream& out;
    std::ostream& err;
    bool& exitRequested;
};

inline std::string_view objView(Tcl_Obj* obj) {
    TclSize len = 0;
    const char* s = Tcl_GetStringFromObj(obj, &len);
    return {s ? s : "", static_cast<size_t>(len)};
}

inline int setError(Tcl_Interp* interp, const std::string& msg) {
    Tcl_SetObjResult(interp, Tcl_NewStringObj(msg.c_str(), static_cast<TclSize>(msg.size())));
    return TCL_ERROR;
}

inline int setStringResult(Tcl_Interp* interp, const std::string& msg) {
    Tcl_SetObjResult(interp, Tcl_NewStringObj(msg.c_str(), static_cast<TclSize>(msg.size())));
    return TCL_OK;
}

} // namespace formalrnm::tcl

#endif // FORMALRNM_HAS_TCL
