// SPDX-License-Identifier: MIT
//
// First pass: creates a signal for every variable and net of the design.
#pragma once

#include "ast_converter_base.hpp"

#include <string>
#include <unordered_set>

namespace slang::ast {
class InstanceSymbol;
class Scope;
class Symbol;
class ValueSymbol;
} // namespace slang::ast

namespace formalrnm::frontend {

class ExprConverter;

class SignalCollector : public AstConverterBase {
public:
    SignalCollector(ConvertContext& ctx, ExprConverter& expr) :
        AstConverterBase(ctx), expr_(expr) {}

    void collect(const slang::ast::InstanceSymbol& top);

private:
    /// `prefix` is the hierarchical name of the scope followed by a dot.
    void collectScope(const slang::ast::Scope& scope, const std::string& prefix);
    void collectMember(const slang::ast::Symbol& member, const std::string& prefix);
    void collectVariable(const slang::ast::ValueSymbol& var, const std::string& prefix);
    void collectInOutAliases(const slang::ast::InstanceSymbol& child);

    ExprConverter& expr_;
    std::unordered_set<const slang::ast::Symbol*> topPorts_; ///< Variables behind the ports.
};

} // namespace formalrnm::frontend
