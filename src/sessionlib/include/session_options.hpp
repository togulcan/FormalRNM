// SPDX-License-Identifier: MIT
//
// Single-source-of-truth registry of scalar Session configuration options.
// Shared by Session, TclShell (auto-registering `set_*` commands and help),
// and Python bindings so front-end surfaces stay in sync without drift.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace formalrnm {

class Session;

enum class OptionValueKind : uint8_t {
    Bool,
    Uint32,
    Uint64,
    Engine,
};

struct SessionOptionSpec {
    std::string_view name;        ///< Canonical option name (e.g. "depth", "timeout_ms").
    std::string_view tclCommand;  ///< Auto-registered Tcl setter (e.g. "set_depth", "set_timeout").
    std::string_view tclAlias;    ///< Optional extra Tcl alias (e.g. "set_timeout_ms"), or "".
    std::string_view valueSyntax; ///< Usage placeholder (e.g. "<N>", "<bool>", "<ms>").
    std::string_view description; ///< Shared help description.
    OptionValueKind kind;
    std::string (*get)(const Session&);
    void (*set)(Session&, std::string_view rawValue);
};

/// Returns the canonical ordered table of scalar Session configuration options.
const std::vector<SessionOptionSpec>& sessionOptionSpecs();

/// Finds an option spec by canonical name (or nullptr if unknown).
const SessionOptionSpec* findSessionOption(std::string_view name);

} // namespace formalrnm
