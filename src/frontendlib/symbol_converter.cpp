// SPDX-License-Identifier: MIT
#include "symbol_converter.hpp"

#include "convert.hpp"
#include "expr_converter.hpp"
#include "stmt_converter.hpp"
#include "type_converter.hpp"

#include <slang/ast/Expression.h>
#include <slang/ast/Statement.h>
#include <slang/ast/TimingControl.h>
#include <slang/ast/expressions/AssignmentExpressions.h>
#include <slang/ast/expressions/ConversionExpression.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/expressions/OperatorExpressions.h>
#include <slang/ast/expressions/SelectExpressions.h>
#include <slang/ast/statements/ConditionalStatements.h>
#include <slang/ast/statements/MiscStatements.h>
#include <slang/ast/symbols/BlockSymbols.h>
#include <slang/ast/symbols/InstanceSymbols.h>
#include <slang/ast/symbols/MemberSymbols.h>
#include <slang/ast/symbols/PortSymbols.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/Type.h>

#include <algorithm>
#include <cctype>
#include <vector>

namespace formalrnm::frontend {

namespace ast = slang::ast;

SymbolConverter::SymbolConverter(ConvertContext& ctx, ExprConverter& exprConverter,
                                 StmtConverter& stmtConverter) :
    AstConverterBase(ctx), exprConverter_(exprConverter), stmtConverter_(stmtConverter) {}

void SymbolConverter::collectHierarchy(const ast::InstanceSymbol& top) {
    collectInstance(top, "", /*isTop=*/true);
}

void SymbolConverter::convertHierarchy(const ast::InstanceSymbol& top) {
    convertInstance(top);
}

void SymbolConverter::collectInstance(const ast::InstanceSymbol& inst, const std::string& prefix,
                                      bool isTop) {
    std::unordered_map<const ast::Symbol*, bool> topPortInternals;
    if (isTop) {
        for (const auto* portSym : inst.body.getPortList()) {
            if (portSym->kind == ast::SymbolKind::Port) {
                const auto& port = portSym->as<ast::PortSymbol>();
                if (port.internalSymbol)
                    topPortInternals[port.internalSymbol] = true;
            }
        }
    }
    collectScope(inst.body, prefix, topPortInternals);
}

void SymbolConverter::collectScope(const ast::Scope& scope, const std::string& prefix,
                                   const std::unordered_map<const ast::Symbol*, bool>& topPorts) {
    for (const auto& member : scope.members()) {
        switch (member.kind) {
            case ast::SymbolKind::Variable:
            case ast::SymbolKind::Net: {
                const auto& valSym = member.as<ast::ValueSymbol>();
                auto sort = TypeConverter::typeToSort(valSym.getType());
                if (!sort)
                    continue;

                std::string fullName = prefix + std::string(valSym.name);
                bool isTopPort = topPorts.contains(&member);
                ctx_.registerSignal(&member, {
                                                 .name = fullName,
                                                 .sort = *sort,
                                                 .kind = ir::SignalKind::Input,
                                                 .location = ctx_.locString(member.location),
                                                 .isTopPort = isTopPort,
                                             });
                break;
            }

            case ast::SymbolKind::Instance: {
                const auto& child = member.as<ast::InstanceSymbol>();
                std::string childPrefix = prefix + std::string(child.name) + ".";
                collectInstance(child, childPrefix, /*isTop=*/false);
                break;
            }

            case ast::SymbolKind::GenerateBlock: {
                const auto& gen = member.as<ast::GenerateBlockSymbol>();
                if (gen.isUninstantiated)
                    break;
                std::string genPrefix = prefix;
                if (!gen.isUnnamed && !gen.name.empty())
                    genPrefix += std::string(gen.name) + ".";
                collectScope(gen, genPrefix, {});
                break;
            }

            case ast::SymbolKind::GenerateBlockArray: {
                const auto& arr = member.as<ast::GenerateBlockArraySymbol>();
                for (size_t idx = 0; idx < arr.entries.size(); ++idx) {
                    const auto* entry = arr.entries[idx];
                    if (!entry || entry->isUninstantiated)
                        continue;
                    std::string elemPrefix =
                        prefix + std::string(arr.name) + "[" + std::to_string(idx) + "].";
                    collectScope(*entry, elemPrefix, {});
                }
                break;
            }

            default:
                break;
        }
    }
}

void SymbolConverter::convertInstance(const ast::InstanceSymbol& inst) {
    convertScope(inst.body);
}

void SymbolConverter::convertScope(const ast::Scope& scope) {
    for (const auto& member : scope.members()) {
        switch (member.kind) {
            case ast::SymbolKind::ContinuousAssign:
                convertContinuousAssign(member.as<ast::ContinuousAssignSymbol>().getAssignment());
                break;

            case ast::SymbolKind::ProceduralBlock:
                convertProceduralBlock(member.as<ast::ProceduralBlockSymbol>());
                break;

            case ast::SymbolKind::Instance: {
                const auto& child = member.as<ast::InstanceSymbol>();
                convertChildPortConnections(child);
                convertInstance(child);
                break;
            }

            case ast::SymbolKind::GenerateBlock: {
                const auto& gen = member.as<ast::GenerateBlockSymbol>();
                if (!gen.isUninstantiated)
                    convertScope(gen);
                break;
            }

            case ast::SymbolKind::GenerateBlockArray: {
                const auto& arr = member.as<ast::GenerateBlockArraySymbol>();
                for (const auto* entry : arr.entries) {
                    if (entry && !entry->isUninstantiated)
                        convertScope(*entry);
                }
                break;
            }

            default:
                break;
        }
    }
}

void SymbolConverter::convertChildPortConnections(const ast::InstanceSymbol& child) {
    ConvertContext::Env emptyEnv;
    for (const auto* conn : child.getPortConnections()) {
        if (!conn || conn->port.kind != ast::SymbolKind::Port)
            continue;
        const auto& port = conn->port.as<ast::PortSymbol>();
        if (!port.internalSymbol)
            continue;
        auto childSigId = ctx_.findSignal(port.internalSymbol);
        if (!childSigId)
            continue;
        const ast::Expression* connExpr = conn->getExpression();
        if (!connExpr)
            continue;

        if (port.direction == ast::ArgumentDirection::In) {
            ir::ExprPtr val = exprConverter_.convert(*connExpr, emptyEnv);
            ctx_.bindWireDriver(*childSigId, val);
        } else if (port.direction == ast::ArgumentDirection::Out) {
            // slang encodes output port bindings as AssignmentExpression(lhs = EmptyArg).
            if (const auto* assign = connExpr->as_if<ast::AssignmentExpression>()) {
                assignContinuousLhs(assign->left(), ts().ref(*childSigId));
            } else {
                assignContinuousLhs(*connExpr, ts().ref(*childSigId));
            }
        }
    }
}

void SymbolConverter::assignContinuousLhs(const ast::Expression& lhs, const ir::ExprPtr& rhs) {
    switch (lhs.kind) {
        case ast::ExpressionKind::NamedValue:
        case ast::ExpressionKind::HierarchicalValue: {
            const auto& nv = lhs.as<ast::ValueExpressionBase>();
            auto id = ctx_.findSignal(&nv.symbol);
            if (!id)
                throw ConvertError("unknown LHS signal: " + std::string(nv.symbol.name));
            ctx_.bindWireDriver(*id, rhs);
            return;
        }
        case ast::ExpressionKind::ElementSelect: {
            const auto& sel = lhs.as<ast::ElementSelectExpression>();
            const auto* nv = sel.value().as_if<ast::ValueExpressionBase>();
            if (!nv)
                throw ConvertError("unsupported complex element-select LHS");
            auto id = ctx_.findSignal(&nv->symbol);
            if (!id)
                throw ConvertError("unknown LHS signal in element select");
            auto idx = ctx_.evalConstInt(sel.selector());
            if (!idx)
                throw ConvertError("non-constant element-select index on LHS");
            auto bit = static_cast<uint32_t>(
                sel.value().type->getFixedRange().translateIndex(static_cast<int32_t>(*idx)));
            ctx_.bindWireSliceDriver(*id, bit, bit, rhs);
            return;
        }
        case ast::ExpressionKind::RangeSelect: {
            const auto& sel = lhs.as<ast::RangeSelectExpression>();
            const auto* nv = sel.value().as_if<ast::ValueExpressionBase>();
            if (!nv)
                throw ConvertError("unsupported complex range-select LHS");
            auto id = ctx_.findSignal(&nv->symbol);
            if (!id)
                throw ConvertError("unknown LHS signal in range select");
            auto [hi, lo] = ctx_.evalRangeBounds(sel);
            ctx_.bindWireSliceDriver(*id, hi, lo, rhs);
            return;
        }
        default:
            throw ConvertError("unsupported continuous assignment LHS kind");
    }
}

void SymbolConverter::convertContinuousAssign(const ast::Expression& expr) {
    const auto* assign = expr.as_if<ast::AssignmentExpression>();
    if (!assign)
        throw ConvertError("expected assignment expression in continuous assign");
    ConvertContext::Env emptyEnv;
    ir::ExprPtr rhs = exprConverter_.convert(assign->right(), emptyEnv);
    assignContinuousLhs(assign->left(), rhs);
}

std::optional<SymbolConverter::ResetInfo> SymbolConverter::detectAsyncReset(
    const ast::TimingControl& timing) {
    std::vector<const ast::SignalEventControl*> events;
    if (timing.kind == ast::TimingControlKind::SignalEvent) {
        events.push_back(&timing.as<ast::SignalEventControl>());
    } else if (timing.kind == ast::TimingControlKind::EventList) {
        for (const auto* ev : timing.as<ast::EventListControl>().events) {
            if (ev && ev->kind == ast::TimingControlKind::SignalEvent)
                events.push_back(&ev->as<ast::SignalEventControl>());
        }
    }
    if (events.size() < 2)
        return std::nullopt;
    // Convention: first event is clock, second is async reset.
    const auto* rstEv = events[1];
    if (const auto* nv = rstEv->expr.as_if<ast::ValueExpressionBase>()) {
        ResetInfo info;
        info.sym = &nv->symbol;
        info.activeLow = (rstEv->edge == ast::EdgeKind::NegEdge);
        return info;
    }
    return std::nullopt;
}

bool SymbolConverter::matchesResetCond(const ast::Expression& condExpr,
                                       const std::optional<ResetInfo>& rstInfo) {
    const ast::Expression* inner = &condExpr;
    bool negated = false;
    while (inner->kind == ast::ExpressionKind::UnaryOp) {
        const auto& u = inner->as<ast::UnaryExpression>();
        if (u.op == ast::UnaryOperator::LogicalNot || u.op == ast::UnaryOperator::BitwiseNot) {
            negated = !negated;
            inner = &u.operand();
        } else {
            break;
        }
    }
    if (inner->kind == ast::ExpressionKind::Conversion)
        inner = &inner->as<ast::ConversionExpression>().operand();

    const auto* nv = inner->as_if<ast::ValueExpressionBase>();
    if (!nv)
        return false;

    if (rstInfo)
        return (&nv->symbol == rstInfo->sym) && (negated == rstInfo->activeLow);

    // Fallback for synchronous reset without async edge: match *rst* / *reset* name.
    std::string name(nv->symbol.name);
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return name.find("rst") != std::string::npos || name.find("reset") != std::string::npos;
}

const ast::Statement* SymbolConverter::findResetBranch(const ast::Statement& stmt,
                                                       const std::optional<ResetInfo>& rstInfo) {
    const ast::Statement* cur = &stmt;
    while (cur) {
        if (cur->kind == ast::StatementKind::Block) {
            cur = &cur->as<ast::BlockStatement>().body;
        } else if (cur->kind == ast::StatementKind::List) {
            const auto& list = cur->as<ast::StatementList>().list;
            if (list.size() == 1)
                cur = list[0];
            else
                break;
        } else {
            break;
        }
    }
    if (!cur || cur->kind != ast::StatementKind::Conditional)
        return nullptr;
    const auto& cond = cur->as<ast::ConditionalStatement>();
    if (cond.conditions.size() == 1 && matchesResetCond(*cond.conditions[0].expr, rstInfo))
        return &cond.ifTrue;
    return nullptr;
}

void SymbolConverter::convertProceduralBlock(const ast::ProceduralBlockSymbol& proc) {
    const ast::Statement& body = proc.getBody();

    if (proc.isFromAssertion) {
        ConvertContext::Env env;
        stmtConverter_.convert(body, env, env, ir::mkTrue(), /*isSequential=*/false);
        return;
    }

    switch (proc.procedureKind) {
        case ast::ProceduralBlockKind::AlwaysComb:
        case ast::ProceduralBlockKind::AlwaysLatch:
            convertCombinationalBlock(body);
            return;

        case ast::ProceduralBlockKind::AlwaysFF:
            convertSequentialBlock(body, /*initiallyClocked=*/true);
            return;

        case ast::ProceduralBlockKind::Always:
            convertSequentialBlock(body, /*initiallyClocked=*/false);
            return;

        case ast::ProceduralBlockKind::Initial:
            convertInitialBlock(body);
            return;

        default:
            throw ConvertError("unsupported procedural block kind");
    }
}

void SymbolConverter::convertCombinationalBlock(const ast::Statement& body) {
    ConvertContext::Env blockingEnv;
    ConvertContext::Env dummyNba;
    stmtConverter_.convert(body, blockingEnv, dummyNba, ir::mkTrue(), /*isSequential=*/false);
    for (const auto& [sym, val] : blockingEnv) {
        if (auto id = ctx_.findSignal(sym))
            ctx_.bindWireDriver(*id, val);
    }
}

void SymbolConverter::convertSequentialBlock(const ast::Statement& body, bool initiallyClocked) {
    const ast::Statement* inner = &body;
    std::optional<ResetInfo> rstInfo;
    bool isClocked = initiallyClocked;

    if (body.kind == ast::StatementKind::Timed) {
        const auto& timed = body.as<ast::TimedStatement>();
        inner = &timed.stmt;
        if (timed.timing.kind == ast::TimingControlKind::ImplicitEvent) {
            // `always @*` is combinational!
            convertCombinationalBlock(*inner);
            return;
        }
        isClocked = true;
        rstInfo = detectAsyncReset(timed.timing);
    }

    if (!isClocked)
        throw ConvertError("unsupported unclocked `always` block");

    // Extract `init` values from the reset branch (if present).
    if (const auto* rstBranch = findResetBranch(*inner, rstInfo)) {
        ConvertContext::Env rstBlock;
        ConvertContext::Env rstNba;
        stmtConverter_.convert(*rstBranch, rstBlock, rstNba, ir::mkTrue(), /*isSequential=*/true);
        for (const auto& [sym, val] : rstNba) {
            if (auto id = ctx_.findSignal(sym))
                ctx_.bindStateInit(*id, val);
        }
    }

    // Symbolically convert the full sequential body for next-state functions.
    ConvertContext::Env blockingEnv;
    ConvertContext::Env nbaEnv;
    stmtConverter_.convert(*inner, blockingEnv, nbaEnv, ir::mkTrue(), /*isSequential=*/true);
    for (const auto& [sym, val] : nbaEnv) {
        if (auto id = ctx_.findSignal(sym))
            ctx_.bindStateNext(*id, val);
    }
}

void SymbolConverter::convertInitialBlock(const ast::Statement& body) {
    ConvertContext::Env blockingEnv;
    ConvertContext::Env nbaEnv;
    stmtConverter_.convert(body, blockingEnv, nbaEnv, ir::mkTrue(), /*isSequential=*/false);
    for (const auto& [sym, val] : blockingEnv) {
        if (auto id = ctx_.findSignal(sym))
            ctx_.bindStateInit(*id, val);
    }
}

} // namespace formalrnm::frontend
