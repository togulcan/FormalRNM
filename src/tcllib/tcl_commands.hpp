// SPDX-License-Identifier: MIT
// Registration functions for grouped Tcl command modules.
#pragma once

#ifdef FORMALRNM_HAS_TCL

#include "tcl_command.hpp"

namespace formalrnm::tcl {

void registerDesignCommands(TclCommandList& cmds);
void registerOptionCommands(TclCommandList& cmds);
void registerCheckCommands(TclCommandList& cmds);
void registerExportCommands(TclCommandList& cmds);
void registerUtilityCommands(TclCommandList& cmds);

} // namespace formalrnm::tcl

#endif // FORMALRNM_HAS_TCL
