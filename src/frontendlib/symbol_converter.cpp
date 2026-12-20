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
#include <slang/ast/symbols/SubroutineSymbols.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/AllTypes.h>
#include <slang/ast/types/NetType.h>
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
                auto leaves = TypeConverter::flattenLeaves(valSym.getType());
                if (leaves.empty())
                    continue;

                bool isTopPort = topPorts.contains(&member);
                std::string loc = ctx_.locString(member.location);
                for (const auto& leaf : leaves) {
                    std::string fullName = prefix + std::string(valSym.name) + leaf.suffix.str();
                    ctx_.registerSignal(ConvertContext::EnvKey{&member, leaf.suffix},
                                        {
                                            .name = std::move(fullName),
                                            .sort = leaf.sort,
                                            .kind = ir::SignalKind::Input,
                                            .location = loc,
                                            .isTopPort = isTopPort,
                                        });
                }
                break;
            }

            case ast::SymbolKind::Instance: {
                const auto& child = member.as<ast::InstanceSymbol>();
                collectChildInOutAliases(child);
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

void SymbolConverter::collectChildInOutAliases(const ast::InstanceSymbol& child) {
    ConvertContext::Env emptyEnv;
    for (const auto* conn : child.getPortConnections()) {
        if (!conn || conn->port.kind != ast::SymbolKind::Port)
            continue;
        const auto& port = conn->port.as<ast::PortSymbol>();
        if (port.direction != ast::ArgumentDirection::InOut)
            continue;
        if (!port.internalSymbol || !ast::ValueSymbol::isKind(port.internalSymbol->kind))
            continue;
        const ast::Expression* connExpr = conn->getExpression();
        if (!connExpr || connExpr->kind == ast::ExpressionKind::EmptyArgument)
            continue;

        const ast::Expression* target = connExpr;
        if (const auto* assign = connExpr->as_if<ast::AssignmentExpression>())
            target = &assign->left();

        auto rp = exprConverter_.tryResolvePath(*target, emptyEnv);
        if (!rp || rp->hasSlice)
            throw ConvertError("unsupported inout port connection target: " +
                               std::string(port.name));

        ctx_.recordInOutAlias(port.internalSymbol, {rp->root, rp->unpackedPath});
    }
}

void SymbolConverter::convertInstance(const ast::InstanceSymbol& inst) {
    convertScope(inst.body);
}

void SymbolConverter::convertScope(const ast::Scope& scope) {
    // Phase A: Continuous assigns and net initializers first so wire aliases (including
    // clock/reset pass-through buffers) are bound before procedural blocks and child instances.
    for (const auto& member : scope.members()) {
        switch (member.kind) {
            case ast::SymbolKind::Net: {
                const auto& netSym = member.as<ast::NetSymbol>();
                if (const auto* init = netSym.getInitializer()) {
                    ConvertContext::Env emptyEnv;
                    auto vals = exprConverter_.convertAggregate(*init, emptyEnv);
                    recordContinuousDriver(&netSym, {}, netSym.getType(), vals);
                }
                break;
            }

            case ast::SymbolKind::ContinuousAssign:
                convertContinuousAssign(member.as<ast::ContinuousAssignSymbol>().getAssignment());
                break;

            case ast::SymbolKind::Variable: {
                const auto& varSym = member.as<ast::VariableSymbol>();
                if (!varSym.flags.has(ast::VariableFlags::CompilerGenerated) &&
                    varSym.getInitializer())
                    deferredVarInits_.push_back(&varSym);
                break;
            }

            default:
                break;
        }
    }

    // Phase B: Child instances, procedural blocks, and generate scopes.
    for (const auto& member : scope.members()) {
        switch (member.kind) {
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
        if (!port.internalSymbol || !ast::ValueSymbol::isKind(port.internalSymbol->kind))
            continue;
        auto leaves =
            TypeConverter::flattenLeaves(port.internalSymbol->as<ast::ValueSymbol>().getType());
        if (leaves.empty())
            continue;
        const ast::Expression* connExpr = conn->getExpression();
        if (!connExpr || connExpr->kind == ast::ExpressionKind::EmptyArgument)
            continue;

        if (port.direction == ast::ArgumentDirection::In) {
            auto vals = exprConverter_.convertAggregate(*connExpr, emptyEnv);
            if (vals.size() != leaves.size())
                throw ConvertError("input port connection shape mismatch: " +
                                   std::string(port.name));
            for (size_t i = 0; i < leaves.size(); ++i) {
                auto childSigId =
                    ctx_.findSignal(ConvertContext::EnvKey{port.internalSymbol, leaves[i].suffix});
                if (childSigId)
                    ctx_.bindWireDriver(*childSigId, vals[i].second);
            }
        } else if (port.direction == ast::ArgumentDirection::Out) {
            ExprConverter::LeafValueList childVals;
            childVals.reserve(leaves.size());
            bool allFound = true;
            for (const auto& leaf : leaves) {
                auto childSigId =
                    ctx_.findSignal(ConvertContext::EnvKey{port.internalSymbol, leaf.suffix});
                if (!childSigId) {
                    allFound = false;
                    break;
                }
                childVals.emplace_back(leaf.suffix, ts().ref(*childSigId));
            }
            if (!allFound)
                continue;
            // slang encodes output port bindings as AssignmentExpression(lhs = EmptyArg).
            if (const auto* assign = connExpr->as_if<ast::AssignmentExpression>()) {
                assignContinuousAggregateLhs(assign->left(), childVals);
            } else {
                assignContinuousAggregateLhs(*connExpr, childVals);
            }
        }
    }
}

void SymbolConverter::recordContinuousDriver(const ast::Symbol* rootSym,
                                             const AggregatePath& basePath, const ast::Type& lhsType,
                                             const ConvertContext::LeafValueList& values) {
    auto canon = ctx_.resolveInOutAlias(rootSym, basePath);
    if (canon.root->kind == ast::SymbolKind::Net) {
        const auto& canonNet = canon.root->as<ast::NetSymbol>();
        const auto& lhsCanon = lhsType.getCanonicalType();
        const auto& netDataCanon = canonNet.netType.getDataType().getCanonicalType();

        // If assigning a whole unpacked array of nets (e.g. `EEnet rails [0:1]; assign rails = ...`),
        // split per array element so each net element resolves independently.
        if (lhsCanon.kind == ast::SymbolKind::FixedSizeUnpackedArrayType &&
            !lhsCanon.isMatching(netDataCanon)) {
            const auto& arrTy = lhsCanon.as<ast::FixedSizeUnpackedArrayType>();
            auto elemLeaves = TypeConverter::flattenLeaves(arrTy.elementType);
            if (!elemLeaves.empty() &&
                values.size() == arrTy.range.width() * elemLeaves.size()) {
                const int32_t step = arrTy.range.isDescending() ? -1 : 1;
                int32_t idx = arrTy.range.left;
                size_t offset = 0;
                for (uint32_t c = 0; c < arrTy.range.width(); ++c, idx += step) {
                    ConvertContext::LeafValueList elemVals;
                    elemVals.reserve(elemLeaves.size());
                    for (size_t k = 0; k < elemLeaves.size(); ++k)
                        elemVals.emplace_back(elemLeaves[k].suffix, values[offset + k].second);
                    offset += elemLeaves.size();
                    recordContinuousDriver(canon.root, canon.path.withIndex(idx),
                                           arrTy.elementType, elemVals);
                }
                return;
            }
        }

        ctx_.addNetDriver(canon, lhsType, values);
        return;
    }

    auto leaves = TypeConverter::flattenLeaves(lhsType);
    if (leaves.size() != values.size())
        throw ConvertError("continuous aggregate assignment leaf count mismatch");
    for (size_t i = 0; i < leaves.size(); ++i) {
        ConvertContext::EnvKey key{canon.root, canon.path.concat(leaves[i].suffix)};
        auto id = ctx_.findSignal(key);
        if (!id)
            throw ConvertError("unknown LHS signal: " + std::string(canon.root->name) +
                               key.path.str());
        ctx_.bindWireDriver(*id, values[i].second);
    }
}

void SymbolConverter::assignContinuousLhs(const ast::Expression& lhs, const ir::ExprPtr& rhs) {
    ConvertContext::Env emptyEnv;
    auto rp = exprConverter_.resolvePath(lhs, emptyEnv);
    if (!rp.hasSlice) {
        recordContinuousDriver(rp.root, rp.unpackedPath, *lhs.type, {{AggregatePath{}, rhs}});
        return;
    }
    auto canon = ctx_.resolveInOutAlias(rp.root, rp.unpackedPath);
    auto id = ctx_.findSignal(canon);
    if (!id)
        throw ConvertError("unknown LHS signal: " + std::string(canon.root->name) +
                           canon.path.str());
    ctx_.bindWireSliceDriver(*id, rp.hi, rp.lo, rhs);
}

void SymbolConverter::assignContinuousAggregateLhs(const ast::Expression& lhs,
                                                   const ConvertContext::LeafValueList& values) {
    auto leaves = TypeConverter::flattenLeaves(*lhs.type);
    if (leaves.size() == 1 && leaves[0].suffix.empty()) {
        if (values.size() != 1)
            throw ConvertError("continuous aggregate/scalar assignment shape mismatch");
        assignContinuousLhs(lhs, values[0].second);
        return;
    }

    ConvertContext::Env emptyEnv;
    auto rp = exprConverter_.resolvePath(lhs, emptyEnv);
    if (rp.hasSlice)
        throw ConvertError("unexpected packed slice on aggregate continuous assignment LHS");
    if (leaves.size() != values.size())
        throw ConvertError("continuous aggregate assignment leaf count mismatch");

    recordContinuousDriver(rp.root, rp.unpackedPath, *lhs.type, values);
}

void SymbolConverter::resolveNets() {
    for (const auto& group : ctx_.netDrivers()) {
        const auto& netSym = group.canonicalTarget.root->as<ast::NetSymbol>();
        const ast::SubroutineSymbol* resolver = netSym.netType.getResolutionFunction();
        auto leaves = TypeConverter::flattenLeaves(*group.valueType);

        ConvertContext::LeafValueList resolved;
        if (resolver != nullptr) {
            resolved = stmtConverter_.convertResolutionFunction(*resolver, group.drivers);
        } else if (group.drivers.size() == 1) {
            resolved = group.drivers[0];
        } else {
            const auto nk = netSym.netType.netKind;
            const bool isWAnd = (nk == ast::NetType::WAnd || nk == ast::NetType::TriAnd);
            const bool isWOr = (nk == ast::NetType::WOr || nk == ast::NetType::TriOr);
            if (!isWAnd && !isWOr) {
                throw ConvertError("multiple drivers on net without a resolution function: " +
                                   std::string(netSym.name) + group.canonicalTarget.path.str());
            }
            resolved.reserve(leaves.size());
            for (size_t k = 0; k < leaves.size(); ++k) {
                if (!leaves[k].sort.isBV())
                    throw ConvertError("built-in wired AND/OR requires bit-vector net: " +
                                       std::string(netSym.name));
                ir::ExprPtr acc =
                    TypeConverter::coerceSort(group.drivers[0][k].second, leaves[k].sort);
                for (size_t d = 1; d < group.drivers.size(); ++d) {
                    ir::ExprPtr rhs =
                        TypeConverter::coerceSort(group.drivers[d][k].second, leaves[k].sort);
                    acc = ir::mkExpr(isWAnd ? ir::Op::BitAnd : ir::Op::BitOr, leaves[k].sort,
                                     {acc, rhs});
                }
                resolved.emplace_back(leaves[k].suffix, std::move(acc));
            }
        }

        if (resolved.size() != leaves.size())
            throw ConvertError("resolved net leaf count mismatch for: " +
                               std::string(netSym.name));

        for (size_t k = 0; k < leaves.size(); ++k) {
            ConvertContext::EnvKey key{group.canonicalTarget.root,
                                       group.canonicalTarget.path.concat(leaves[k].suffix)};
            auto id = ctx_.findSignal(key);
            if (!id)
                throw ConvertError("unknown net leaf signal: " + std::string(netSym.name) +
                                   key.path.str());
            ctx_.bindWireDriver(*id, resolved[k].second);
        }
    }

    // Connect each child `inout` port's local signal leaves to read the resolved canonical net.
    for (const auto& [childPortSym, canonTarget] : ctx_.inOutAliases()) {
        auto leaves = TypeConverter::flattenLeaves(childPortSym->as<ast::ValueSymbol>().getType());
        for (const auto& leaf : leaves) {
            auto childId = ctx_.findSignal(ConvertContext::EnvKey{childPortSym, leaf.suffix});
            auto canonId = ctx_.findSignal(
                ConvertContext::EnvKey{canonTarget.root, canonTarget.path.concat(leaf.suffix)});
            if (childId && canonId && *childId != *canonId)
                ctx_.bindWireDriver(*childId, ts().ref(*canonId));
        }
    }
}

void SymbolConverter::applyVariableInitializers() {
    ConvertContext::Env emptyEnv;
    for (const auto* varSym : deferredVarInits_) {
        const auto* init = varSym->getInitializer();
        if (!init)
            continue;
        auto leaves = TypeConverter::flattenLeaves(varSym->getType());
        if (leaves.empty())
            continue;
        auto vals = exprConverter_.convertAggregate(*init, emptyEnv);
        if (vals.size() != leaves.size())
            throw ConvertError("initializer shape mismatch for variable: " +
                               std::string(varSym->name));
        for (size_t i = 0; i < leaves.size(); ++i) {
            auto id = ctx_.findSignal(ConvertContext::EnvKey{varSym, leaves[i].suffix});
            if (!id)
                continue;
            // Combinational wires evaluate their continuous/always_comb definition at cycle 0;
            // state/unassigned variables take the declaration initializer as cycle-0 State::init.
            if (ts().signals[*id].kind != ir::SignalKind::Wire)
                ctx_.bindStateInit(*id, vals[i].second);
        }
    }
}

void SymbolConverter::convertContinuousAssign(const ast::Expression& expr) {
    const auto* assign = expr.as_if<ast::AssignmentExpression>();
    if (!assign)
        throw ConvertError("expected assignment expression in continuous assign");
    ConvertContext::Env emptyEnv;
    auto lhsLeaves = TypeConverter::flattenLeaves(*assign->left().type);
    if (lhsLeaves.size() > 1 || (!lhsLeaves.empty() && !lhsLeaves[0].suffix.empty())) {
        auto vals = exprConverter_.convertAggregate(assign->right(), emptyEnv);
        assignContinuousAggregateLhs(assign->left(), vals);
        return;
    }
    ir::ExprPtr rhs = exprConverter_.convert(assign->right(), emptyEnv);
    assignContinuousLhs(assign->left(), rhs);
}

bool SymbolConverter::isConfiguredResetEvent(const ast::SignalEventControl& ev) const {
    if (!ctx_.resetSignal())
        return false;
    const auto* nv = ev.expr.as_if<ast::ValueExpressionBase>();
    if (!nv)
        return false;
    auto id = ctx_.findSignal(&nv->symbol);
    if (!id)
        return false;
    return ctx_.resolveWireAlias(*id) == *ctx_.resetSignal();
}

bool SymbolConverter::matchesResetCond(const ast::Expression& condExpr, ir::SignalId targetSigId,
                                       bool activeLow) const {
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

    // Also match explicit comparisons such as `rst_n == 1'b0` or `rst == 1'b1`.
    if (inner->kind == ast::ExpressionKind::BinaryOp) {
        const auto& bin = inner->as<ast::BinaryExpression>();
        if (bin.op == ast::BinaryOperator::Equality || bin.op == ast::BinaryOperator::Inequality ||
            bin.op == ast::BinaryOperator::CaseEquality ||
            bin.op == ast::BinaryOperator::CaseInequality) {
            auto trySide = [&](const ast::Expression& sigExpr,
                               const ast::Expression& valExpr) -> std::optional<bool> {
                const ast::Expression* s = &sigExpr;
                if (s->kind == ast::ExpressionKind::Conversion)
                    s = &s->as<ast::ConversionExpression>().operand();
                const auto* nv = s->as_if<ast::ValueExpressionBase>();
                if (!nv)
                    return std::nullopt;
                auto id = ctx_.findSignal(&nv->symbol);
                if (!id || ctx_.resolveWireAlias(*id) != targetSigId)
                    return std::nullopt;
                auto cv = ctx_.evalConstInt(valExpr);
                if (!cv || (*cv != 0 && *cv != 1))
                    return std::nullopt;
                bool isNe = (bin.op == ast::BinaryOperator::Inequality ||
                             bin.op == ast::BinaryOperator::CaseInequality);
                bool testsZero = (*cv == 0) ^ isNe ^ negated;
                return testsZero == activeLow;
            };
            if (auto r = trySide(bin.left(), bin.right()))
                return *r;
            if (auto r = trySide(bin.right(), bin.left()))
                return *r;
        }
        return false;
    }

    const auto* nv = inner->as_if<ast::ValueExpressionBase>();
    if (!nv)
        return false;

    auto id = ctx_.findSignal(&nv->symbol);
    if (!id)
        return false;
    return ctx_.resolveWireAlias(*id) == targetSigId && negated == activeLow;
}

const ast::Statement* SymbolConverter::findResetBranch(const ast::Statement& stmt,
                                                       ir::SignalId targetSigId,
                                                       bool activeLow) const {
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
    if (cond.conditions.size() == 1 &&
        matchesResetCond(*cond.conditions[0].expr, targetSigId, activeLow))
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
            convertCombinationalBlock(body);
            return;

        case ast::ProceduralBlockKind::AlwaysLatch:
            throw ConvertError(
                "always_latch is not supported in FormalRNM's synchronous subset "
                "(use always_ff for state or always_comb for combinational logic)");

        case ast::ProceduralBlockKind::AlwaysFF:
            convertSequentialBlock(body, /*isAlwaysFF=*/true);
            return;

        case ast::ProceduralBlockKind::Always:
            convertSequentialBlock(body, /*isAlwaysFF=*/false);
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
    if (!dummyNba.empty()) {
        throw ConvertError(
            "non-blocking assignment (<=) is not supported inside a combinational block");
    }
    for (const auto& [key, val] : blockingEnv) {
        if (auto id = ctx_.findSignal(key))
            ctx_.bindWireDriver(*id, val);
    }
}

void SymbolConverter::convertSequentialBlock(const ast::Statement& body, bool isAlwaysFF) {
    if (body.kind != ast::StatementKind::Timed) {
        throw ConvertError(
            "unsupported unclocked `always` block (use `always_comb`, `always @*`, or "
            "`always_ff @(posedge <clk>)`)");
    }

    const auto& timed = body.as<ast::TimedStatement>();
    const ast::Statement* inner = &timed.stmt;
    std::optional<std::pair<ir::SignalId, bool>> structuralAsyncReset;

    switch (timed.timing.kind) {
        case ast::TimingControlKind::ImplicitEvent:
            if (isAlwaysFF)
                throw ConvertError("always_ff requires an explicit posedge clock event");
            // `always @*` / `always @(*)` is purely combinational.
            convertCombinationalBlock(*inner);
            return;

        case ast::TimingControlKind::SignalEvent:
            ctx_.validateClockEvent(timed.timing.as<ast::SignalEventControl>());
            break;

        case ast::TimingControlKind::EventList: {
            const auto& list = timed.timing.as<ast::EventListControl>();
            std::vector<const ast::SignalEventControl*> events;
            events.reserve(list.events.size());
            for (const auto* ev : list.events) {
                if (!ev || ev->kind != ast::TimingControlKind::SignalEvent) {
                    throw ConvertError(
                        "unsupported timing control in sensitivity list (time delays and "
                        "non-signal events are not supported)");
                }
                const auto& sigEv = ev->as<ast::SignalEventControl>();
                if (sigEv.iffCondition)
                    throw ConvertError("gated events (`iff`) are not supported");
                if (sigEv.edge == ast::EdgeKind::None) {
                    throw ConvertError(
                        "event-driven / level-sensitive `always @(...)` blocks are not supported "
                        "(use `always_comb` or `always @*` for combinational logic)");
                }
                events.push_back(&sigEv);
            }

            if (events.size() == 1) {
                ctx_.validateClockEvent(*events[0]);
            } else if (events.size() == 2) {
                auto eventSigInfo = [&](const ast::SignalEventControl& ev)
                    -> std::optional<std::pair<ir::SignalId, bool>> {
                    if (ev.edge != ast::EdgeKind::PosEdge && ev.edge != ast::EdgeKind::NegEdge)
                        return std::nullopt;
                    const auto* nv = ev.expr.as_if<ast::ValueExpressionBase>();
                    if (!nv)
                        return std::nullopt;
                    auto id = ctx_.findSignal(&nv->symbol);
                    if (!id)
                        return std::nullopt;
                    return std::pair{ctx_.resolveWireAlias(*id),
                                     ev.edge == ast::EdgeKind::NegEdge};
                };

                const ast::SignalEventControl* clkEv = events[0];
                const ast::SignalEventControl* rstEv = events[1];
                if (events[0]->edge == ast::EdgeKind::NegEdge &&
                    events[1]->edge == ast::EdgeKind::PosEdge) {
                    // FormalRNM's clock is always posedge, so `@(negedge R or posedge clk)`
                    // unambiguously identifies `events[1]` as the clock even if explicit
                    // `set_reset` names a different signal.
                    clkEv = events[1];
                    rstEv = events[0];
                } else if (isConfiguredResetEvent(*events[0]) &&
                           !isConfiguredResetEvent(*events[1])) {
                    clkEv = events[1];
                    rstEv = events[0];
                } else {
                    // Support reversed active-high `@(posedge arst or posedge clk)` structurally.
                    auto info0 = eventSigInfo(*events[0]);
                    auto info1 = eventSigInfo(*events[1]);
                    bool e0MatchesIf =
                        info0 && findResetBranch(*inner, info0->first, info0->second) != nullptr;
                    bool e1MatchesIf =
                        info1 && findResetBranch(*inner, info1->first, info1->second) != nullptr;
                    if (e0MatchesIf && !e1MatchesIf && events[1]->edge == ast::EdgeKind::PosEdge) {
                        clkEv = events[1];
                        rstEv = events[0];
                    }
                }
                ctx_.validateClockEvent(*clkEv);

                if (rstEv->edge != ast::EdgeKind::PosEdge &&
                    rstEv->edge != ast::EdgeKind::NegEdge) {
                    throw ConvertError(
                        "unsupported async reset edge in sensitivity list (expected posedge or "
                        "negedge)");
                }
                const auto* rstNv = rstEv->expr.as_if<ast::ValueExpressionBase>();
                if (!rstNv)
                    throw ConvertError("async reset event must reference a named signal");
                auto rstId = ctx_.findSignal(&rstNv->symbol);
                const auto* clkNv = clkEv->expr.as_if<ast::ValueExpressionBase>();
                auto clkId = clkNv ? ctx_.findSignal(&clkNv->symbol) : std::nullopt;
                if (rstId && clkId &&
                    ctx_.resolveWireAlias(*rstId) == ctx_.resolveWireAlias(*clkId)) {
                    throw ConvertError(
                        "conflicting edges on the same clock signal are not supported");
                }
                if (rstId) {
                    structuralAsyncReset = {ctx_.resolveWireAlias(*rstId),
                                            rstEv->edge == ast::EdgeKind::NegEdge};
                }
            } else {
                throw ConvertError(
                    "sensitivity list with more than 2 edge events is not supported");
            }
            break;
        }

        default:
            throw ConvertError(
                "time delays (#delay) and unsupported timing controls are not supported");
    }

    // Extract `State::init`:
    //   1. Explicit `ConvertOptions::reset`: match ONLY that signal and polarity (sync or async).
    //   2. Default (`autoAsyncReset == true`, no explicit override): match unambiguous structural
    //      async reset edges (`@(posedge clk or negedge/posedge R)` + matching top-level `if`),
    //      never guessing by signal name or synchronous-only `if` conditions.
    //   3. Disabled (`autoAsyncReset == false` and no explicit `reset`): no reset init extraction.
    const ast::Statement* rstBranch = nullptr;
    if (ctx_.resetSignal()) {
        rstBranch = findResetBranch(*inner, *ctx_.resetSignal(), ctx_.resetActiveLow());
    } else if (ctx_.options().autoAsyncReset && structuralAsyncReset) {
        rstBranch =
            findResetBranch(*inner, structuralAsyncReset->first, structuralAsyncReset->second);
    }

    if (rstBranch) {
        ConvertContext::Env rstBlock;
        ConvertContext::Env rstNba;
        stmtConverter_.convert(*rstBranch, rstBlock, rstNba, ir::mkTrue(), /*isSequential=*/true);
        for (const auto& [key, _] : rstBlock) {
            if (auto id = ctx_.findSignal(key)) {
                throw ConvertError("blocking assignment (=) to signal '" + ts().signals[*id].name +
                                   "' inside a clocked reset branch is not supported (use <=)");
            }
        }
        for (const auto& [key, val] : rstNba) {
            if (auto id = ctx_.findSignal(key))
                ctx_.bindStateInit(*id, val);
        }
    }

    // Symbolically convert the full sequential body for next-state functions.
    ConvertContext::Env blockingEnv;
    ConvertContext::Env nbaEnv;
    stmtConverter_.convert(*inner, blockingEnv, nbaEnv, ir::mkTrue(), /*isSequential=*/true);
    for (const auto& [key, _] : blockingEnv) {
        if (auto id = ctx_.findSignal(key)) {
            throw ConvertError("blocking assignment (=) to signal '" + ts().signals[*id].name +
                               "' inside a clocked block is not supported (use non-blocking <=)");
        }
    }
    for (const auto& [key, val] : nbaEnv) {
        if (auto id = ctx_.findSignal(key))
            ctx_.bindStateNext(*id, val);
    }
}

void SymbolConverter::convertInitialBlock(const ast::Statement& body) {
    ConvertContext::Env blockingEnv;
    ConvertContext::Env nbaEnv;
    stmtConverter_.convert(body, blockingEnv, nbaEnv, ir::mkTrue(), /*isSequential=*/false);
    if (!nbaEnv.empty())
        throw ConvertError("non-blocking assignment (<=) is not supported in initial blocks");
    for (const auto& [key, val] : blockingEnv) {
        if (auto id = ctx_.findSignal(key))
            ctx_.bindStateInit(*id, val);
    }
}

} // namespace formalrnm::frontend
