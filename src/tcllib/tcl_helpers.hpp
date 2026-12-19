// SPDX-License-Identifier: MIT
// Shared internal Tcl helpers and command execution context.
#pragma once

#ifdef FORMALRNM_HAS_TCL

#include "session.hpp"

#include <tcl.h>

#include <charconv>
#include <cstdint>
#include <ostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace formalrnm::detail {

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

inline uint32_t parsePositiveUint(std::string_view s, const char* what) {
    uint64_t val = 0;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), val);
    if (ec != std::errc{} || ptr != s.data() + s.size() || val == 0 || val > 100000) {
        throw std::runtime_error(std::string("invalid ") + what + ": '" + std::string(s) +
                                 "' (expected positive integer)");
    }
    return static_cast<uint32_t>(val);
}

inline Engine parseEngineName(std::string_view s) {
    if (s == "bmc")
        return Engine::Bmc;
    if (s == "kinduction" || s == "k-induction" || s == "ind")
        return Engine::KInduction;
    throw std::runtime_error("unknown engine '" + std::string(s) +
                             "' (expected 'bmc' or 'kinduction')");
}

inline const char* stateToString(Session::State st) {
    switch (st) {
        case Session::State::Empty: return "empty";
        case Session::State::Elaborated: return "elaborated";
        case Session::State::Converted: return "converted";
        case Session::State::Proved: return "proved";
    }
    return "unknown";
}

} // namespace formalrnm::detail

#endif // FORMALRNM_HAS_TCL
