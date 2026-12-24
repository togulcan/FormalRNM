// SPDX-License-Identifier: MIT
// Command pattern base class for FormalRNM Tcl commands.
#pragma once

#ifdef FORMALRNM_HAS_TCL

#include "tcl_args.hpp"
#include "tcl_helpers.hpp"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace formalrnm::tcl {

class TclCommand {
public:
    virtual ~TclCommand() = default;

    /// Primary command name and any aliases (e.g. {"read", "read_sv", "analyze"}).
    virtual std::vector<std::string_view> names() const = 0;

    /// Executes the command against `ctx`, returning TCL_OK or TCL_ERROR. An exception is
    /// reported as a Tcl error with its message.
    virtual int execute(Tcl_Interp* interp, int objc, Tcl_Obj* const objv[],
                        TclCommandContext& ctx) = 0;
};

using TclCommandList = std::vector<std::unique_ptr<TclCommand>>;

/// A command that needs nothing of the interpreter but strings: it gets its arguments and returns
/// the result.
class SimpleCommand final : public TclCommand {
public:
    using Body = std::function<std::string(TclCommandContext& ctx, const TclArgs& args)>;

    static constexpr size_t kAnyNumber = static_cast<size_t>(-1);

    /// `usage` is the error message for a call with fewer than `minArgs` or more than `maxArgs`
    /// arguments.
    SimpleCommand(std::string_view name, std::string usage, size_t minArgs, size_t maxArgs,
                  Body body);

    std::vector<std::string_view> names() const override { return {name_}; }
    int execute(Tcl_Interp* interp, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override;

private:
    std::string_view name_;
    std::string usage_;
    size_t minArgs_;
    size_t maxArgs_;
    Body body_;
};

} // namespace formalrnm::tcl

#endif // FORMALRNM_HAS_TCL
