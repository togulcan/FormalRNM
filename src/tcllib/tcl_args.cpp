// SPDX-License-Identifier: MIT
#include "tcl_args.hpp"

#ifdef FORMALRNM_HAS_TCL

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace formalrnm::tcl {

TclArgs toArgs(int objc, Tcl_Obj* const objv[]) {
    TclArgs args;
    for (int i = 1; i < objc; ++i)
        args.push_back(objView(objv[i]));
    return args;
}

TclOptionParser& TclOptionParser::flag(std::string_view name, Action action) {
    options_.push_back({name, std::move(action), {}});
    return *this;
}

TclOptionParser& TclOptionParser::value(std::string_view name, ValueAction action) {
    options_.push_back({name, {}, std::move(action)});
    return *this;
}

void TclOptionParser::parse(const TclArgs& args, size_t first) const {
    for (size_t i = first; i < args.size(); ++i) {
        const auto option = std::ranges::find(options_, args[i], &Option::name);
        if (option == options_.end()) {
            std::string message = complaint_;
            if (const auto pos = message.find("{}"); pos != std::string::npos)
                message.replace(pos, 2, args[i]);
            throw std::runtime_error(message);
        }
        if (option->onFlag) {
            option->onFlag();
            continue;
        }
        if (i + 1 >= args.size())
            throw std::runtime_error("missing value for " + std::string(args[i]));
        option->onValue(args[++i]);
    }
}

} // namespace formalrnm::tcl

#endif // FORMALRNM_HAS_TCL
