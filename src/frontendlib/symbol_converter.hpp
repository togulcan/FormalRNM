// SPDX-License-Identifier: MIT
// Symbol and hierarchy conversion: instances, scopes, ports, assigns, processes.
#pragma once

#include "ast_converter_base.hpp"
#include "ir.hpp"

#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slang::ast {
class Expression;
class InstanceSymbol;
class ProceduralBlockSymbol;
class Scope;
class SignalEventControl;
class Statement;
class Symbol;
class Type;
class VariableSymbol;
} // namespace slang::ast

namespace formalrnm::frontend {

class ExprConverter;
class StmtConverter;

class SymbolConverter final : public AstConverterBase {
public:
    SymbolConverter(ConvertContext& ctx, ExprConverter& exprConverter,
                    StmtConverter& stmtConverter);

    std::string_view converterName() const override { return "SymbolConverter"; }

    void collectHierarchy(const slang::ast::InstanceSymbol& top);
    void convertHierarchy(const slang::ast::InstanceSymbol& top);
    void resolveNets();
    void applyVariableInitializers();

private:
    void collectInstance(const slang::ast::InstanceSymbol& inst, const std::string& prefix,
                         bool isTop);
    void collectScope(const slang::ast::Scope& scope, const std::string& prefix,
                      const std::unordered_map<const slang::ast::Symbol*, bool>& topPorts);
    void collectChildInOutAliases(const slang::ast::InstanceSymbol& child);

    void convertInstance(const slang::ast::InstanceSymbol& inst);
    void convertScope(const slang::ast::Scope& scope);
    void convertChildPortConnections(const slang::ast::InstanceSymbol& child);
    void convertContinuousAssign(const slang::ast::Expression& expr);
    void assignContinuousLhs(const slang::ast::Expression& lhs, const ir::ExprPtr& rhs);
    void assignContinuousAggregateLhs(const slang::ast::Expression& lhs,
                                      const ConvertContext::LeafValueList& values);
    void recordContinuousDriver(const slang::ast::Symbol* rootSym, const AggregatePath& basePath,
                                const slang::ast::Type& lhsType,
                                const ConvertContext::LeafValueList& values);

    void convertProceduralBlock(const slang::ast::ProceduralBlockSymbol& proc);
    void convertCombinationalBlock(const slang::ast::Statement& body);
    void convertSequentialBlock(const slang::ast::Statement& body, bool isAlwaysFF);
    void convertInitialBlock(const slang::ast::Statement& body);

    bool isConfiguredResetEvent(const slang::ast::SignalEventControl& ev) const;
    bool matchesResetCond(const slang::ast::Expression& condExpr, ir::SignalId targetSigId,
                          bool activeLow) const;
    const slang::ast::Statement* findResetBranch(const slang::ast::Statement& stmt,
                                                 ir::SignalId targetSigId, bool activeLow) const;

    ExprConverter& exprConverter_;
    StmtConverter& stmtConverter_;
    std::vector<const slang::ast::VariableSymbol*> deferredVarInits_;
};

} // namespace formalrnm::frontend
