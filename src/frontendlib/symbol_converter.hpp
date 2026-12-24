// SPDX-License-Identifier: MIT
// Symbol and hierarchy conversion: instances, scopes, ports, assigns, processes.
#pragma once

#include "ast_converter_base.hpp"
#include "ir.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slang::ast {
class Expression;
class InstanceSymbol;
class PrimitiveInstanceSymbol;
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

private:
    void collectInstance(const slang::ast::InstanceSymbol& inst, const std::string& prefix,
                         bool isTop);
    void collectScope(const slang::ast::Scope& scope, const std::string& prefix,
                      const std::unordered_map<const slang::ast::Symbol*, bool>& topPorts);
    void collectMember(const slang::ast::Symbol& member, const std::string& prefix, bool isTopPort);
    void collectChildInOutAliases(const slang::ast::InstanceSymbol& child);

    /// Converts the contents of an instance or generate scope. `prefix` is its hierarchical name
    /// followed by a dot (empty for the top module).
    void convertScope(const slang::ast::Scope& scope, const std::string& prefix);
    void convertDeclaration(const slang::ast::Symbol& member);
    void convertBehavior(const slang::ast::Symbol& member, const std::string& prefix);
    void convertGate(const slang::ast::PrimitiveInstanceSymbol& gate);
    void convertChildPortConnections(const slang::ast::InstanceSymbol& child);
    void convertContinuousAssign(const slang::ast::Expression& expr, const std::string& loc);
    void assignContinuousLhs(const slang::ast::Expression& lhs, const ir::ExprPtr& rhs,
                             const std::string& loc);
    void assignContinuousAggregateLhs(const slang::ast::Expression& lhs,
                                      const ConvertContext::LeafValueList& values,
                                      const std::string& loc);
    void recordContinuousDriver(const slang::ast::Symbol* rootSym, const AggregatePath& basePath,
                                const slang::ast::Type& lhsType,
                                const ConvertContext::LeafValueList& values,
                                const std::string& loc);

    void convertProceduralBlock(const slang::ast::ProceduralBlockSymbol& proc);
    void convertCombinationalBlock(const slang::ast::Statement& body, const std::string& loc);
    void convertSequentialBlock(const slang::ast::Statement& body, bool initiallyClocked,
                                const std::string& loc);
    /// Multi-clock mode: any list of edge or level-sensitive events.
    void convertEventBlock(const slang::ast::Statement& body,
                           const std::vector<const slang::ast::SignalEventControl*>& events,
                           const std::string& loc);
    void convertClockedBody(const slang::ast::Statement& body, const std::string& loc);

    using UpdateFn = std::function<void(ir::SignalId, const ir::ExprPtr&)>;
    /// Calls `bindFn` with the final value of every module-level variable that was written.
    void forEachModuleUpdate(const ConvertContext::Env& blockEnv, const ConvertContext::Env& nbaEnv,
                             const UpdateFn& bindFn);
    /// Converts one branch in isolation (e.g. a reset branch, for initial values).
    void convertBranchUpdates(const slang::ast::Statement& branch, const UpdateFn& bindFn);
    void convertInitialBlock(const slang::ast::Statement& body, const std::string& loc);

    bool isConfiguredResetEvent(const slang::ast::SignalEventControl& ev) const;
    bool matchesResetCond(const slang::ast::Expression& condExpr, ir::SignalId targetSigId,
                          bool activeLow) const;
    const slang::ast::Statement* findResetBranch(const slang::ast::Statement& stmt,
                                                 ir::SignalId targetSigId, bool activeLow) const;

    ExprConverter& exprConverter_;
    StmtConverter& stmtConverter_;
};

} // namespace formalrnm::frontend
