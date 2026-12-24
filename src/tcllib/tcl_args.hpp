// SPDX-License-Identifier: MIT
// Declarative parsing of Tcl command arguments.
#pragma once

#ifdef FORMALRNM_HAS_TCL

#include "tcl_helpers.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace formalrnm::tcl {

/// The arguments of a call, without the name of the command.
using TclArgs = std::vector<std::string_view>;

TclArgs toArgs(int objc, Tcl_Obj* const objv[]);

/// The options that a command accepts, with their effects.
class TclOptionParser {
public:
    using Action = std::function<void()>;
    using ValueAction = std::function<void(std::string_view)>;

    /// `complaint` is the error message for an unknown argument. `{}` in it stands for that
    /// argument.
    explicit TclOptionParser(std::string complaint) : complaint_(std::move(complaint)) {}

    TclOptionParser& flag(std::string_view name, Action action);
    TclOptionParser& value(std::string_view name, ValueAction action);

    /// Runs the actions for `args` from position `first` on, in order. Throws
    /// `std::runtime_error` for an unknown argument or a missing value.
    void parse(const TclArgs& args, size_t first = 0) const;

private:
    struct Option {
        std::string_view name;
        Action onFlag;       ///< Set for an option without a value.
        ValueAction onValue; ///< Set for an option with a value.
    };

    std::string complaint_;
    std::vector<Option> options_;
};

} // namespace formalrnm::tcl

#endif // FORMALRNM_HAS_TCL
