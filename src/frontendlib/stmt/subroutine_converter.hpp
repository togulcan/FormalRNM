// SPDX-License-Identifier: MIT
//
// Inlines functions and tasks at their call.
#pragma once

#include "ast_converter_base.hpp"
#include "exec_state.hpp"
#include "function_inliner.hpp"

#include <string>
#include <vector>

namespace slang::ast {
class CallExpression;
class SubroutineSymbol;
class Symbol;
class Type;
} // namespace slang::ast

namespace formalrnm::frontend {

class ExprConverter;
class StmtConverter;
class TargetWriter;

class SubroutineConverter final : public AstConverterBase, public FunctionInliner {
public:
    SubroutineConverter(ConvertContext& ctx, ExprConverter& expr, StmtConverter& stmt,
                        TargetWriter& targets, ProcessState& process) :
        AstConverterBase(ctx), expr_(expr), stmt_(stmt), targets_(targets), process_(process) {}

    LeafValueList inlineCall(const slang::ast::SubroutineSymbol& sub,
                             const std::vector<LeafValueList>& argValues,
                             const Env& callerEnv) override;
    /// Calls the resolution function of a nettype with the values of all drivers.
    LeafValueList resolveDrivers(const slang::ast::SubroutineSymbol& resolver,
                                 const std::vector<LeafValueList>& driverValues);
    /// A task, or a void function, called as a statement.
    void convertCallStatement(const slang::ast::CallExpression& call, const ExecState& state);

    /// Gives a variable the value that it has before its first assignment.
    void bindUnassigned(const slang::ast::Symbol& var, const slang::ast::Type& type, bool isStatic,
                        Env& env);

private:
    void checkCallDepth(const std::string& what, const slang::ast::SubroutineSymbol& sub) const;
    void bindArgument(const slang::ast::Symbol& formal, const slang::ast::Type& type,
                      const LeafValueList& values, const slang::ast::SubroutineSymbol& sub,
                      Env& env);
    void warnAboutOuterReads(const slang::ast::SubroutineSymbol& task);
    LeafValueList executeFunctionBody(const slang::ast::SubroutineSymbol& sub, Env& fnEnv);

    ExprConverter& expr_;
    StmtConverter& stmt_;
    TargetWriter& targets_;
    ProcessState& process_;
};

} // namespace formalrnm::frontend
