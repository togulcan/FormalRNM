// SPDX-License-Identifier: MIT
//
// Second pass: converts the contents of all instances and generate scopes.
#pragma once

#include "ast_converter_base.hpp"
#include "continuous_assigner.hpp"
#include "process_converter.hpp"

#include <string>

namespace slang::ast {
class InstanceSymbol;
class PortConnection;
class PrimitiveInstanceSymbol;
class Scope;
class Symbol;
class VariableSymbol;
} // namespace slang::ast

namespace formalrnm::frontend {

class ExprConverter;
class StmtConverter;

class HierarchyConverter final : public AstConverterBase {
public:
    HierarchyConverter(ConvertContext& ctx, ExprConverter& expr, StmtConverter& stmt) :
        AstConverterBase(ctx), expr_(expr), assigner_(ctx, expr), processes_(ctx, stmt) {}

    void convert(const slang::ast::InstanceSymbol& top);

private:
    /// `prefix` is the hierarchical name of the scope followed by a dot (empty for the top module).
    void convertScope(const slang::ast::Scope& scope, const std::string& prefix);
    void convertDeclaration(const slang::ast::Symbol& member);
    void convertVariableInit(const slang::ast::VariableSymbol& var);
    void convertBehavior(const slang::ast::Symbol& member, const std::string& prefix);
    void convertGate(const slang::ast::PrimitiveInstanceSymbol& gate);
    void convertPorts(const slang::ast::InstanceSymbol& child);
    void convertPort(const slang::ast::InstanceSymbol& child,
                     const slang::ast::PortConnection& conn, const std::string& loc);
    void warnIgnoredDelay(const std::string& what, const std::string& loc);

    ExprConverter& expr_;
    ContinuousAssigner assigner_;
    ProcessConverter processes_;
};

} // namespace formalrnm::frontend
