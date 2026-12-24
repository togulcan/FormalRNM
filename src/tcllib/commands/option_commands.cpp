// SPDX-License-Identifier: MIT
// Session option Tcl commands: `set_<option>`, set_option, get_option, property selection.
#include "tcl_commands.hpp"

#ifdef FORMALRNM_HAS_TCL

#include "option_registry.hpp"

namespace formalrnm::tcl {

namespace {

/// Generic Tcl setter generated directly from `OptionSpec`, preventing
/// command drift between Tcl, Session, and Python.
class OptionSetterCommand final : public TclCommand {
public:
    explicit OptionSetterCommand(const OptionSpec& spec) : spec_(spec) {}

    std::vector<std::string_view> names() const override {
        if (spec_.tclAlias.empty())
            return {spec_.tclCommand};
        return {spec_.tclCommand, spec_.tclAlias};
    }

    int execute(Tcl_Interp* ip, int objc, Tcl_Obj* const objv[],
                TclCommandContext& ctx) override {
        if (objc != 2) {
            return setError(ip, "usage: " + std::string(spec_.tclCommand) + " " +
                                    std::string(spec_.valueSyntax));
        }
        std::string_view value = objView(objv[1]);
        if (spec_.isBool()) { // whatever Tcl itself accepts as a boolean
            int flag = 0;
            if (Tcl_GetBooleanFromObj(ip, objv[1], &flag) != TCL_OK)
                return TCL_ERROR;
            value = flag != 0 ? "1" : "0";
        }
        ctx.session.setOption(spec_.name, value);
        return setStringResult(ip, ctx.session.getOption(spec_.name));
    }

private:
    const OptionSpec& spec_;
};

} // namespace

void registerOptionCommands(TclCommandList& cmds) {
    for (const auto& spec : optionSpecs())
        cmds.push_back(std::make_unique<OptionSetterCommand>(spec));

    cmds.push_back(std::make_unique<SimpleCommand>(
        "set_option", "set_option <name> <value>", 2, 2,
        [](TclCommandContext& ctx, const TclArgs& args) {
            ctx.session.setOption(args[0], args[1]);
            return ctx.session.getOption(args[0]);
        }));
    cmds.push_back(std::make_unique<SimpleCommand>(
        "get_option", "get_option <name>", 1, 1,
        [](TclCommandContext& ctx, const TclArgs& args) {
            return ctx.session.getOption(args[0]);
        }));
    cmds.push_back(std::make_unique<SimpleCommand>(
        "select_property", "select_property <name>", 1, 1,
        [](TclCommandContext& ctx, const TclArgs& args) {
            ctx.session.selectProperty(std::string(args[0]));
            return std::string(args[0]);
        }));
    cmds.push_back(std::make_unique<SimpleCommand>(
        "clear_property", "clear_property", 0, 0, [](TclCommandContext& ctx, const TclArgs&) {
            ctx.session.clearPropertySelection();
            return std::string();
        }));
}

} // namespace formalrnm::tcl

#endif // FORMALRNM_HAS_TCL
