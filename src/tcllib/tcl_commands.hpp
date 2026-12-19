// SPDX-License-Identifier: MIT
// Registration functions for grouped Tcl command modules.
#pragma once

#ifdef FORMALRNM_HAS_TCL

#include "tcl_command.hpp"

#include <memory>
#include <vector>

namespace formalrnm::detail {

using TclCommandList = std::vector<std::unique_ptr<TclCommand>>;

void registerDesignCommands(TclCommandList& cmds);
void registerProverCommands(TclCommandList& cmds);
void registerUtilityCommands(TclCommandList& cmds);

} // namespace formalrnm::detail

#endif // FORMALRNM_HAS_TCL
