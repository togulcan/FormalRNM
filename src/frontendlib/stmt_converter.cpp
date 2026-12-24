// SPDX-License-Identifier: MIT
#include "stmt_converter.hpp"

#include "assertion_converter.hpp"
#include "convert.hpp"
#include "expr_converter.hpp"
#include "type_converter.hpp"

#include <slang/ast/ASTVisitor.h>
#include <slang/ast/Expression.h>
#include <slang/ast/Statement.h>
#include <slang/ast/expressions/AssignmentExpressions.h>
#include <slang/ast/expressions/CallExpression.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/expressions/OperatorExpressions.h>
#include <slang/ast/expressions/SelectExpressions.h>
#include <slang/ast/statements/ConditionalStatements.h>
#include <slang/ast/statements/LoopStatements.h>
#include <slang/ast/statements/MiscStatements.h>
#include <slang/ast/symbols/BlockSymbols.h>
#include <slang/ast/symbols/SubroutineSymbols.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/AllTypes.h>
#include <slang/ast/types/Type.h>

#include <iterator>
#include <set>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace formalrnm::frontend {

namespace ast = slang::ast;

namespace {

class DepthGuard {
public:
    explicit DepthGuard(uint32_t& depth) : depth_(depth) { ++depth_; }
    ~DepthGuard() { --depth_; }

    DepthGuard(const DepthGuard&) = delete;
    DepthGuard& operator=(const DepthGuard&) = delete;

private:
    uint32_t& depth_;
};

/// Finds a variable declared outside of a task that the task reads directly.
class OuterReadFinder : public ast::ASTVisitor<OuterReadFinder, ast::VisitFlags::AllGood> {
public:
    explicit OuterReadFinder(const ConvertContext& ctx) : ctx_(ctx) {}

    void handle(const ast::ValueExpressionBase& expr) {
        if (!found && ctx_.findSignal(&expr.symbol))
            found = &expr.symbol;
    }
    void handle(const ast::AssignmentExpression& expr) {
        // A plain target is written, not read.
        if (expr.isCompound() || !ast::ValueExpressionBase::isKind(expr.left().kind))
            expr.left().visit(*this);
        expr.right().visit(*this);
    }

    const ast::Symbol* found = nullptr;

private:
    const ConvertContext& ctx_;
};

class PendingNbaScope {
public:
    PendingNbaScope(const ConvertContext::Env*& slot, const ConvertContext::Env* env) :
        slot_(slot), prev_(std::exchange(slot, env)) {}
    ~PendingNbaScope() { slot_ = prev_; }

    PendingNbaScope(const PendingNbaScope&) = delete;
    PendingNbaScope& operator=(const PendingNbaScope&) = delete;

private:
    const ConvertContext::Env*& slot_;
    const ConvertContext::Env* prev_;
};

} // namespace

StmtConverter::StmtConverter(ConvertContext& ctx, ExprConverter& exprConverter,
                             AssertionConverter& assertionConverter) :
    AstConverterBase(ctx), exprConverter_(exprConverter),
    assertionConverter_(assertionConverter) {}

void StmtConverter::writeTarget(const ast::Expression& lhs, const ir::ExprPtr& rhs,
                                ConvertContext::Env& blockingEnv, ConvertContext::Env& targetEnv) {
    if (lhs.kind != ast::ExpressionKind::Concatenation &&
        !exprConverter_.tryResolvePath(lhs, blockingEnv)) {
        writeDynamicTarget(lhs, {{AggregatePath{}, rhs}}, blockingEnv, targetEnv);
        return;
    }
    for (const auto& part : exprConverter_.splitTarget(lhs, rhs, blockingEnv))
        writePart(part, blockingEnv, targetEnv);
}

void StmtConverter::writePart(const ExprConverter::TargetPart& part,
                              ConvertContext::Env& blockingEnv, ConvertContext::Env& targetEnv) {
    const auto& rp = part.path;
    ConvertContext::EnvKey key{rp.root, rp.unpackedPath};
    checkWrite(key, targetEnv);

    if (!rp.hasSlice) {
        auto sort = TypeConverter::typeToSort(*part.expr->type);
        if (!sort)
            throw ConvertError("unsupported LHS variable type: " + std::string(rp.root->name) +
                               rp.unpackedPath.str());
        targetEnv[std::move(key)] = TypeConverter::coerceSort(part.value, *sort);
        return;
    }

    if (!targetEnv.contains(key) && !blockingEnv.contains(key)) {
        // Partial write: the remaining bits hold their old value.
        if (auto id = ctx_.findSignal(key))
            heldSignals_.insert(*id);
    }
    ir::ExprPtr cur = targetEnv.contains(key) ? targetEnv[key]
                                              : ctx_.readSymbol(*rp.root, blockingEnv,
                                                                rp.unpackedPath);
    targetEnv[std::move(key)] =
        TypeConverter::replaceSlice(cur, cur->sort.width, rp.hi, rp.lo, part.value);
}

void StmtConverter::writeAggregateTarget(const ast::Expression& lhs, const LeafValueList& values,
                                         ConvertContext::Env& blockingEnv,
                                         ConvertContext::Env& targetEnv) {
    auto leaves = TypeConverter::flattenLeaves(*lhs.type);
    if (leaves.size() == 1 && leaves[0].suffix.empty()) {
        if (values.size() != 1)
            throw ConvertError("aggregate/scalar assignment shape mismatch");
        writeTarget(lhs, values[0].second, blockingEnv, targetEnv);
        return;
    }

    if (leaves.size() != values.size())
        throw ConvertError("aggregate assignment leaf count mismatch");
    if (!exprConverter_.tryResolvePath(lhs, blockingEnv)) {
        writeDynamicTarget(lhs, values, blockingEnv, targetEnv);
        return;
    }
    auto rp = exprConverter_.resolvePath(lhs, blockingEnv);
    if (rp.hasSlice)
        throw ConvertError("unexpected packed slice on aggregate assignment LHS");

    for (size_t i = 0; i < leaves.size(); ++i) {
        ConvertContext::EnvKey key{rp.root, rp.unpackedPath.concat(leaves[i].suffix)};
        checkWrite(key, targetEnv);
        targetEnv[std::move(key)] = TypeConverter::coerceSort(values[i].second, leaves[i].sort);
    }
}

void StmtConverter::checkWrite(const ConvertContext::EnvKey& key,
                               const ConvertContext::Env& targetEnv) const {
    if (region_ == Region::Function && ctx_.findSignal(key)) {
        throw ConvertError("a function called in an expression assigns '" +
                           std::string(key.root->name) + key.path.str() +
                           "', which is declared outside it; such side effects are not supported");
    }
    if (pendingNba_ && &targetEnv == pendingNba_ && !ctx_.findSignal(key)) {
        throw ConvertError("non-blocking assignment to the local variable '" +
                           std::string(key.root->name) + "' is not supported");
    }
    if (pendingNba_ && &targetEnv != pendingNba_ && pendingNba_->contains(key)) {
        throw ConvertError("blocking assignment to '" + std::string(key.root->name) +
                           key.path.str() +
                           "' after a non-blocking assignment to it in the same block is not "
                           "supported");
    }
}

void StmtConverter::writeDynamicTarget(const ast::Expression& lhs, const LeafValueList& values,
                                       ConvertContext::Env& blockingEnv,
                                       ConvertContext::Env& targetEnv) {
    const auto targets = exprConverter_.dynamicTargets(lhs, blockingEnv);
    const auto leaves = TypeConverter::flattenLeaves(*lhs.type);

    auto current = [&](const ConvertContext::EnvKey& key) {
        if (!targetEnv.contains(key) && !blockingEnv.contains(key)) {
            if (auto id = ctx_.findSignal(key))
                heldSignals_.insert(*id); // keeps its old value unless it is selected
        }
        const auto it = targetEnv.find(key);
        return it != targetEnv.end() ? it->second : ctx_.readSymbol(*key.root, blockingEnv, key.path);
    };

    std::vector<ConvertContext::EnvKey> slicedKeys; // in order of first occurrence
    std::unordered_map<ConvertContext::EnvKey, std::vector<const ExprConverter::DynamicTarget*>,
                       ConvertContext::EnvKeyHash>
        slices;
    for (const auto& t : targets) {
        if (t.path.hasSlice) {
            ConvertContext::EnvKey key{t.path.root, t.path.unpackedPath};
            auto& group = slices[key];
            if (group.empty())
                slicedKeys.push_back(key);
            group.push_back(&t);
            continue;
        }
        for (size_t i = 0; i < leaves.size(); ++i) {
            ConvertContext::EnvKey key{t.path.root, t.path.unpackedPath.concat(leaves[i].suffix)};
            checkWrite(key, targetEnv);
            ir::ExprPtr cur = current(key);
            targetEnv[std::move(key)] = ir::mkIte(
                t.cond, TypeConverter::coerceSort(values[i].second, leaves[i].sort), cur);
        }
    }

    // Packed variables: build each run of bits that the same choices affect exactly once.
    const uint32_t valueW = static_cast<uint32_t>(lhs.type->getBitWidth());
    for (const auto& key : slicedKeys) {
        checkWrite(key, targetEnv);
        const ir::ExprPtr cur = current(key);
        const ir::ExprPtr value =
            TypeConverter::coerceSort(values.at(0).second, ir::Sort::bv(valueW));
        const auto& group = slices[key];
        std::set<uint32_t> bounds{0, cur->sort.width};
        for (const auto* t : group) {
            bounds.insert(t->path.lo);
            bounds.insert(t->path.hi + 1);
        }
        std::vector<ir::ExprPtr> parts; // most significant first
        for (auto it = std::next(bounds.begin()); it != bounds.end(); ++it) {
            const uint32_t lo = *std::prev(it);
            const uint32_t hi = *it - 1;
            ir::ExprPtr bits = ir::mkExtract(cur, hi, lo);
            for (const auto* t : group) {
                if (t->path.lo <= lo && hi <= t->path.hi) {
                    const uint32_t from = lo - t->path.lo + t->skip;
                    bits = ir::mkIte(t->cond, ir::mkExtract(value, from + hi - lo, from), bits);
                }
            }
            parts.insert(parts.begin(), std::move(bits));
        }
        targetEnv[key] = parts.size() == 1
                             ? TypeConverter::coerceSort(parts[0], cur->sort)
                             : ir::mkExpr(ir::Op::Concat, cur->sort, std::move(parts));
    }
}

void StmtConverter::mergeEnvs(const ir::ExprPtr& cond, const ConvertContext::Env& thenEnv,
                              const ConvertContext::Env& elseEnv, ConvertContext::Env& outEnv,
                              const ConvertContext::Env& thenFallbackEnv,
                              const ConvertContext::Env& elseFallbackEnv,
                              const ConvertContext::Env* initThenEnv,
                              const ConvertContext::Env* initElseEnv) {
    std::vector<ConvertContext::EnvKey> keys;
    for (const auto& [k, _] : thenEnv)
        keys.push_back(k);
    for (const auto& [k, _] : elseEnv) {
        if (!thenEnv.contains(k))
            keys.push_back(k);
    }

    for (const auto& key : keys) {
        if (initThenEnv && initElseEnv) {
            auto itCurT = thenEnv.find(key);
            auto itInitT = initThenEnv->find(key);
            auto itCurF = elseEnv.find(key);
            auto itInitF = initElseEnv->find(key);
            bool tUnchanged = (itCurT == thenEnv.end() && itInitT == initThenEnv->end()) ||
                              (itCurT != thenEnv.end() && itInitT != initThenEnv->end() &&
                               itCurT->second == itInitT->second);
            bool fUnchanged = (itCurF == elseEnv.end() && itInitF == initElseEnv->end()) ||
                              (itCurF != elseEnv.end() && itInitF != initElseEnv->end() &&
                               itCurF->second == itInitF->second);
            if (tUnchanged && fUnchanged)
                continue;
        }
        auto findRaw = [&](const ConvertContext::Env& e,
                           const ConvertContext::Env& fallback) -> ir::ExprPtr {
            if (auto it = e.find(key); it != e.end())
                return it->second;
            if (auto it = outEnv.find(key); it != outEnv.end())
                return it->second;
            if (auto it = fallback.find(key); it != fallback.end())
                return it->second;
            if (auto id = ctx_.findSignal(key)) {
                heldSignals_.insert(*id); // unassigned on this path: holds its old value
                return ts().ref(*id);
            }
            return nullptr;
        };

        ir::ExprPtr tVal = findRaw(thenEnv, thenFallbackEnv);
        ir::ExprPtr fVal = findRaw(elseEnv, elseFallbackEnv);
        if (!tVal && !fVal)
            continue;
        ir::Sort targetSort = tVal ? tVal->sort : fVal->sort;
        if (!tVal)
            tVal = TypeConverter::defaultZero(targetSort);
        if (!fVal)
            fVal = TypeConverter::defaultZero(targetSort);
        outEnv[key] = ir::mkIte(cond, TypeConverter::coerceSort(tVal, targetSort),
                                TypeConverter::coerceSort(fVal, targetSort));
    }
}

void StmtConverter::mergeReturnState(const ir::ExprPtr& cond, const ReturnState& thenRet,
                                     const ReturnState& elseRet, ReturnState& outRet) {
    outRet.returned = ir::mkIte(cond, thenRet.returned, elseRet.returned);
    for (size_t i = 0; i < outRet.value.size(); ++i) {
        ir::Sort s = outRet.value[i].second->sort;
        ir::ExprPtr tv = TypeConverter::coerceSort(thenRet.value[i].second, s);
        ir::ExprPtr fv = TypeConverter::coerceSort(elseRet.value[i].second, s);
        outRet.value[i].second = ir::mkIte(cond, tv, fv);
    }
}

void StmtConverter::convertGuardedForReturn(const ast::Statement& stmt,
                                            ConvertContext::Env& blockingEnv,
                                            ConvertContext::Env& nbaEnv,
                                            const ir::ExprPtr& pathCond, bool isSequential,
                                            ReturnState* retState) {
    if (!retState) {
        convert(stmt, blockingEnv, nbaEnv, pathCond, isSequential);
        return;
    }
    if (auto r = retState->returned->constBool(); r && *r)
        return;
    if (auto r = retState->returned->constBool(); r && !*r) {
        convert(stmt, blockingEnv, nbaEnv, pathCond, isSequential, {}, retState);
        return;
    }

    // A prior branch or iteration may have returned under a symbolic guard.
    ReturnState prevRet = *retState;
    ConvertContext::Env prevBlock = blockingEnv;
    ConvertContext::Env childBlock = blockingEnv;
    ConvertContext::Env prevNba = nbaEnv;
    ConvertContext::Env childNba = nbaEnv;
    ReturnState childRet = prevRet;
    childRet.returned = ir::mkFalse();

    convert(stmt, childBlock, childNba, ir::mkAnd(pathCond, ir::mkNot(prevRet.returned)),
            isSequential, {}, &childRet);

    mergeEnvs(prevRet.returned, prevBlock, childBlock, blockingEnv, prevBlock, prevBlock);
    if (isSequential)
        mergeEnvs(prevRet.returned, prevNba, childNba, nbaEnv, prevBlock, childBlock);
    retState->returned = ir::mkOr(prevRet.returned, childRet.returned);
    for (size_t i = 0; i < retState->value.size(); ++i) {
        ir::Sort s = retState->value[i].second->sort;
        retState->value[i].second =
            ir::mkIte(prevRet.returned, prevRet.value[i].second,
                      TypeConverter::coerceSort(childRet.value[i].second, s));
    }
}

void StmtConverter::convert(const ast::Statement& stmt, ConvertContext::Env& blockingEnv,
                            ConvertContext::Env& nbaEnv, const ir::ExprPtr& pathCond,
                            bool isSequential, const std::string& label, ReturnState* retState) {
    ConvertContext::PathScope pathScope(ctx_, pathCond);
    try {
        convertStatement(stmt, blockingEnv, nbaEnv, pathCond, isSequential, label, retState);
    } catch (const ConvertError& err) {
        ctx_.rethrowWithLocation(err, stmt.sourceRange.start());
    }
}

void StmtConverter::convertStatement(const ast::Statement& stmt, ConvertContext::Env& blockingEnv,
                                     ConvertContext::Env& nbaEnv, const ir::ExprPtr& pathCond,
                                     bool isSequential, const std::string& label,
                                     ReturnState* retState) {
    switch (stmt.kind) {
        case ast::StatementKind::Empty:
            return;

        case ast::StatementKind::List: {
            for (const auto* child : stmt.as<ast::StatementList>().list) {
                if (!child)
                    continue;
                if (retState) {
                    if (auto r = retState->returned->constBool(); r && *r)
                        break;
                }
                convertGuardedForReturn(*child, blockingEnv, nbaEnv, pathCond, isSequential,
                                        retState);
            }
            return;
        }

        case ast::StatementKind::Block: {
            const auto& blk = stmt.as<ast::BlockStatement>();
            if (blk.blockKind != ast::StatementBlockKind::Sequential) {
                // Parallel processes have no fixed order, and those of `join_none` start only when
                // the parent process waits.
                throw ConvertError("fork blocks are not supported" +
                                   (ctx_.locString(stmt.sourceRange.start()).empty()
                                        ? std::string{}
                                        : " at " + ctx_.locString(stmt.sourceRange.start())));
            }
            std::string blkLabel = label;
            if (blk.blockSymbol && !blk.blockSymbol->name.empty())
                blkLabel = std::string(blk.blockSymbol->name);
            convert(blk.body, blockingEnv, nbaEnv, pathCond, isSequential, blkLabel, retState);
            return;
        }

        case ast::StatementKind::VariableDeclaration:
            convertVarDecl(stmt.as<ast::VariableDeclStatement>(), blockingEnv);
            return;

        case ast::StatementKind::ExpressionStatement:
            convertExprStmt(stmt.as<ast::ExpressionStatement>(), blockingEnv, nbaEnv, isSequential);
            return;

        case ast::StatementKind::Conditional:
            convertConditional(stmt.as<ast::ConditionalStatement>(), blockingEnv, nbaEnv, pathCond,
                               isSequential, retState);
            return;

        case ast::StatementKind::Case:
            convertCase(stmt.as<ast::CaseStatement>(), blockingEnv, nbaEnv, pathCond, isSequential,
                        retState);
            return;

        case ast::StatementKind::ForLoop:
            convertForLoop(stmt.as<ast::ForLoopStatement>(), blockingEnv, nbaEnv, pathCond,
                           isSequential, retState);
            return;

        case ast::StatementKind::ForeachLoop:
            convertForeachLoop(stmt.as<ast::ForeachLoopStatement>(), blockingEnv, nbaEnv, pathCond,
                               isSequential, retState);
            return;

        case ast::StatementKind::RepeatLoop:
            convertRepeatLoop(stmt.as<ast::RepeatLoopStatement>(), blockingEnv, nbaEnv, pathCond,
                              isSequential, retState);
            return;

        case ast::StatementKind::Return:
            convertReturn(stmt.as<ast::ReturnStatement>(), blockingEnv, retState);
            return;

        case ast::StatementKind::ImmediateAssertion:
            assertionConverter_.convertImmediate(stmt.as<ast::ImmediateAssertionStatement>(),
                                                 blockingEnv, pathCond, label);
            return;

        case ast::StatementKind::ConcurrentAssertion:
            assertionConverter_.convertConcurrent(stmt.as<ast::ConcurrentAssertionStatement>(),
                                                  pathCond, label);
            return;

        case ast::StatementKind::Timed:
            throw ConvertError(
                "intra-procedural timing/delay control (#delay / @event) is not supported" +
                (stmt.sourceRange.start()
                     ? (" at " + ctx_.locString(stmt.sourceRange.start()))
                     : std::string{}));

        default:
            throw ConvertError("unsupported statement kind in FormalRNM subset");
    }
}

StmtConverter::LeafValueList StmtConverter::executeFunctionBody(const ast::SubroutineSymbol& sub,
                                                                ConvertContext::Env& fnEnv) {
    auto retLeaves = TypeConverter::flattenLeaves(sub.getReturnType());
    if (retLeaves.empty())
        throw ConvertError("unsupported return type in function: " + std::string(sub.name));

    if (sub.returnValVar) {
        bindUnassigned(*sub.returnValVar, sub.getReturnType(),
                       sub.defaultLifetime == ast::VariableLifetime::Static, fnEnv);
    }

    ReturnState retState;
    retState.returnType = &sub.getReturnType();
    retState.returned = ir::mkFalse();
    retState.value.reserve(retLeaves.size());
    for (const auto& leaf : retLeaves)
        retState.value.emplace_back(leaf.suffix, TypeConverter::defaultZero(leaf.sort));

    ConvertContext::Env dummyNba;
    const RegionGuard region(*this, Region::Function);
    const PendingNbaScope pending(pendingNba_, nullptr);
    // Immediate assertions in the body apply only if the call is executed.
    convert(sub.getBody(), fnEnv, dummyNba, ctx_.pathCond(), /*isSequential=*/false, {}, &retState);

    LeafValueList result;
    result.reserve(retLeaves.size());
    for (size_t i = 0; i < retLeaves.size(); ++i) {
        ir::ExprPtr fallback = retState.value[i].second;
        if (sub.returnValVar) {
            ConvertContext::EnvKey retKey{sub.returnValVar, retLeaves[i].suffix};
            if (auto it = fnEnv.find(retKey); it != fnEnv.end())
                fallback = it->second;
        }
        result.emplace_back(retLeaves[i].suffix,
                            ir::mkIte(retState.returned, retState.value[i].second, fallback));
    }
    return result;
}

StmtConverter::LeafValueList StmtConverter::convertFunctionCall(
    const ast::SubroutineSymbol& sub, const std::vector<LeafValueList>& argValues,
    const ConvertContext::Env& callerEnv) {
    if (sub.subroutineKind != ast::SubroutineKind::Function)
        throw ConvertError("only user-defined functions are supported (not tasks): " +
                           std::string(sub.name));
    if (sub.hasOutputArgs())
        throw ConvertError("functions with output/inout/ref arguments are not supported: " +
                           std::string(sub.name));
    const uint32_t maxInlineDepth = ctx_.options().maxInlineDepth;
    if (fnCallDepth_ >= maxInlineDepth) {
        throw ConvertError("recursive function call exceeded maximum inline depth (" +
                           std::to_string(maxInlineDepth) +
                           "; configurable via max_inline_depth): " + std::string(sub.name));
    }

    DepthGuard guard(fnCallDepth_);

    auto formalArgs = sub.getArguments();
    if (formalArgs.size() != argValues.size())
        throw ConvertError("argument count mismatch in call to function: " +
                           std::string(sub.name));

    ConvertContext::Env fnEnv = callerEnv;
    for (size_t i = 0; i < formalArgs.size(); ++i) {
        const auto* formal = formalArgs[i];
        auto leaves = TypeConverter::flattenLeaves(formal->getType());
        if (leaves.size() != argValues[i].size())
            throw ConvertError("argument shape mismatch in call to function: " +
                               std::string(sub.name));
        for (size_t k = 0; k < leaves.size(); ++k) {
            fnEnv[ConvertContext::EnvKey{formal, leaves[k].suffix}] =
                TypeConverter::coerceSort(argValues[i][k].second, leaves[k].sort);
        }
    }

    return executeFunctionBody(sub, fnEnv);
}

StmtConverter::LeafValueList StmtConverter::convertResolutionFunction(
    const ast::SubroutineSymbol& resolver, const std::vector<LeafValueList>& driverValues) {
    if (resolver.subroutineKind != ast::SubroutineKind::Function)
        throw ConvertError("nettype resolution routine must be a function: " +
                           std::string(resolver.name));
    if (resolver.hasOutputArgs())
        throw ConvertError("nettype resolution function cannot have output/inout/ref arguments: " +
                           std::string(resolver.name));
    const uint32_t maxInlineDepth = ctx_.options().maxInlineDepth;
    if (fnCallDepth_ >= maxInlineDepth) {
        throw ConvertError("resolution function exceeded maximum inline depth (" +
                           std::to_string(maxInlineDepth) +
                           "; configurable via max_inline_depth): " + std::string(resolver.name));
    }

    DepthGuard guard(fnCallDepth_);

    auto formalArgs = resolver.getArguments();
    if (formalArgs.size() != 1)
        throw ConvertError("nettype resolution function must take 1 dynamic array argument: " +
                           std::string(resolver.name));

    const auto* formal = formalArgs[0];
    const auto& argCanon = formal->getType().getCanonicalType();
    if (argCanon.kind != ast::SymbolKind::DynamicArrayType)
        throw ConvertError("nettype resolution function argument must be a dynamic array: " +
                           std::string(resolver.name));

    const auto& elemType = argCanon.as<ast::DynamicArrayType>().elementType;
    auto elemLeaves = TypeConverter::flattenLeaves(elemType);
    if (elemLeaves.empty())
        throw ConvertError("unsupported nettype element type in resolution function: " +
                           std::string(resolver.name));

    ConvertContext::Env fnEnv;
    for (size_t d = 0; d < driverValues.size(); ++d) {
        if (driverValues[d].size() != elemLeaves.size())
            throw ConvertError("driver value shape mismatch for resolution function: " +
                               std::string(resolver.name));
        AggregatePath elemPrefix;
        elemPrefix.pushIndex(static_cast<int32_t>(d));
        for (size_t k = 0; k < elemLeaves.size(); ++k) {
            fnEnv[ConvertContext::EnvKey{formal, elemPrefix.concat(elemLeaves[k].suffix)}] =
                TypeConverter::coerceSort(driverValues[d][k].second, elemLeaves[k].sort);
        }
    }

    ConvertContext::DynamicArrayScope dynScope(ctx_, formal,
                                               static_cast<uint32_t>(driverValues.size()));
    return executeFunctionBody(resolver, fnEnv);
}

void StmtConverter::convertVarDecl(const ast::VariableDeclStatement& decl,
                                   ConvertContext::Env& blockingEnv) {
    auto leaves = TypeConverter::flattenLeaves(decl.symbol.getType());
    if (leaves.empty())
        throw ConvertError("unsupported local variable type: " + std::string(decl.symbol.name));
    const bool isStatic = decl.symbol.lifetime == ast::VariableLifetime::Static;
    if (isStatic && region_ == Region::Clocked) {
        if (ctx_.findSignal(ConvertContext::EnvKey{&decl.symbol, leaves[0].suffix}))
            return; // initialized once, before simulation starts
        ConvertContext::LeafValueList vals;
        if (const auto* init = decl.symbol.getInitializer())
            vals = exprConverter_.convertAggregate(*init, {});
        for (size_t i = 0; i < leaves.size(); ++i) {
            const auto id =
                ctx_.registerPersistentLocal(decl.symbol, leaves[i].suffix, leaves[i].sort);
            if (!vals.empty())
                ctx_.bindExplicitInit(id, vals.at(i).second, /*fromVarDecl=*/true);
            else if (!leaves[i].fourState)
                ctx_.bindExplicitInit(id, TypeConverter::defaultZero(leaves[i].sort),
                                      /*fromVarDecl=*/true);
        }
        return;
    }
    if (isStatic && region_ != Region::Initial) {
        bindUnassigned(decl.symbol, decl.symbol.getType(), isStatic, blockingEnv);
        return;
    }
    if (const auto* init = decl.symbol.getInitializer()) {
        auto vals = exprConverter_.convertAggregate(*init, blockingEnv);
        if (vals.size() != leaves.size())
            throw ConvertError("initializer shape mismatch for local variable: " +
                               std::string(decl.symbol.name));
        for (size_t i = 0; i < leaves.size(); ++i) {
            blockingEnv[ConvertContext::EnvKey{&decl.symbol, leaves[i].suffix}] =
                TypeConverter::coerceSort(vals[i].second, leaves[i].sort);
        }
    } else {
        bindUnassigned(decl.symbol, decl.symbol.getType(), /*isStatic=*/false, blockingEnv);
    }
}

void StmtConverter::bindUnassigned(const ast::Symbol& var, const ast::Type& type, bool isStatic,
                                   ConvertContext::Env& env) {
    // A static variable holds whatever an earlier execution left in it, an automatic one its
    // default: 0 for `real` and 2-state types, X otherwise.
    for (const auto& leaf : TypeConverter::flattenLeaves(type)) {
        env[ConvertContext::EnvKey{&var, leaf.suffix}] =
            isStatic || leaf.fourState ? ctx_.uninitializedLocal(var, leaf.suffix, leaf.sort)
                                       : TypeConverter::defaultZero(leaf.sort);
    }
}

void StmtConverter::convertCallStatement(const ast::CallExpression& call,
                                         ConvertContext::Env& blockingEnv,
                                         ConvertContext::Env& nbaEnv, bool isSequential) {
    if (call.isSystemCall()) {
        // Output during simulation has no effect on the design.
        static const std::unordered_set<std::string_view> kIgnored{
            "$display", "$write", "$strobe", "$monitor", "$info", "$warning"};
        if (kIgnored.contains(call.getSubroutineName()))
            return;
        throw ConvertError("unsupported system task: " + std::string(call.getSubroutineName()));
    }
    const auto* subPtr = std::get<const ast::SubroutineSymbol*>(call.subroutine);
    if (!subPtr)
        throw ConvertError("invalid subroutine call target");
    const auto& sub = *subPtr;
    if (sub.subroutineKind == ast::SubroutineKind::Function && !sub.getReturnType().isVoid())
        throw ConvertError("the result of function '" + std::string(sub.name) + "' is not used");
    const uint32_t maxInlineDepth = ctx_.options().maxInlineDepth;
    if (fnCallDepth_ >= maxInlineDepth) {
        throw ConvertError("recursive call exceeded maximum inline depth (" +
                           std::to_string(maxInlineDepth) +
                           "; configurable via max_inline_depth): " + std::string(sub.name));
    }
    DepthGuard guard(fnCallDepth_);

    if (region_ == Region::Combinational && sub.subroutineKind == ast::SubroutineKind::Task) {
        OuterReadFinder reads(ctx_);
        sub.getBody().visit(reads);
        if (reads.found) {
            ctx_.addWarning("task '" + std::string(sub.name) + "' reads '" +
                            std::string(reads.found->name) +
                            "', but a combinational block is not sensitive to variables read "
                            "inside a task (IEEE 1800 9.2.2.2.1); simulators may keep an old "
                            "value where FormalRNM updates it");
        }
    }

    // slang passes `lhs = <EmptyArgument>` for output and inout arguments.
    const auto formals = sub.getArguments();
    const auto actuals = call.arguments();
    if (formals.size() != actuals.size())
        throw ConvertError("argument count mismatch in call to: " + std::string(sub.name));
    std::vector<const ast::Expression*> outputs(formals.size(), nullptr);
    std::vector<LeafValueList> inputs(formals.size());
    for (size_t i = 0; i < formals.size(); ++i) {
        const auto dir = formals[i]->direction;
        if (dir == ast::ArgumentDirection::Ref)
            throw ConvertError("ref arguments are not supported: " + std::string(sub.name));
        if (dir != ast::ArgumentDirection::In) {
            const auto* assign = actuals[i]->as_if<ast::AssignmentExpression>();
            if (!assign)
                throw ConvertError("unsupported output argument in call to: " +
                                   std::string(sub.name));
            outputs[i] = &assign->left();
        }
        if (dir != ast::ArgumentDirection::Out)
            inputs[i] = exprConverter_.convertAggregate(outputs[i] ? *outputs[i] : *actuals[i],
                                                        blockingEnv);
    }
    const bool isStatic = sub.defaultLifetime == ast::VariableLifetime::Static;
    for (size_t i = 0; i < formals.size(); ++i) {
        const auto leaves = TypeConverter::flattenLeaves(formals[i]->getType());
        if (formals[i]->direction == ast::ArgumentDirection::Out) {
            bindUnassigned(*formals[i], formals[i]->getType(), isStatic, blockingEnv);
            continue;
        }
        if (leaves.size() != inputs[i].size())
            throw ConvertError("argument shape mismatch in call to: " + std::string(sub.name));
        for (size_t k = 0; k < leaves.size(); ++k) {
            blockingEnv[ConvertContext::EnvKey{formals[i], leaves[k].suffix}] =
                TypeConverter::coerceSort(inputs[i][k].second, leaves[k].sort);
        }
    }

    ReturnState ret;
    ret.returnType = &sub.getReturnType();
    ret.returned = ir::mkFalse();
    convert(sub.getBody(), blockingEnv, nbaEnv, ctx_.pathCond(), isSequential, {}, &ret);

    for (size_t i = 0; i < formals.size(); ++i) {
        const auto leaves = TypeConverter::flattenLeaves(formals[i]->getType());
        LeafValueList result;
        for (const auto& leaf : leaves) {
            const ConvertContext::EnvKey key{formals[i], leaf.suffix};
            result.emplace_back(leaf.suffix, blockingEnv.at(key));
            blockingEnv.erase(key);
        }
        if (outputs[i])
            writeAggregateTarget(*outputs[i], result, blockingEnv, blockingEnv);
    }
}

void StmtConverter::convertStepExpr(const ast::Expression& expr, ConvertContext::Env& blockingEnv,
                                    ConvertContext::Env& nbaEnv, bool isSequential) {
    const PendingNbaScope pending(pendingNba_, isSequential ? &nbaEnv : nullptr);
    if (expr.kind == ast::ExpressionKind::Assignment) {
        const auto& assign = expr.as<ast::AssignmentExpression>();
        if (assign.timingControl != nullptr) {
            if (assign.timingControl->kind == ast::TimingControlKind::Delay ||
                assign.timingControl->kind == ast::TimingControlKind::Delay3) {
                std::string loc = ctx_.locString(assign.sourceRange.start());
                ctx_.addWarning("intra-assignment delay" +
                                (loc.empty() ? std::string{} : (" at " + loc)) +
                                " is ignored (zero-delay cycle model)");
            } else {
                throw ConvertError("intra-assignment event control is not supported");
            }
        }
        if (assign.isNonBlocking() && !isSequential) {
            throw ConvertError(
                "non-blocking assignment (<=) is only supported inside clocked sequential blocks");
        }
        ConvertContext::Env& target =
            (assign.isNonBlocking() && isSequential) ? nbaEnv : blockingEnv;

        if (!assign.isCompound()) {
            auto lhsLeaves = TypeConverter::flattenLeaves(*assign.left().type);
            if (lhsLeaves.size() > 1 || (!lhsLeaves.empty() && !lhsLeaves[0].suffix.empty())) {
                auto vals = exprConverter_.convertAggregate(assign.right(), blockingEnv);
                writeAggregateTarget(assign.left(), vals, blockingEnv, target);
                return;
            }
            ir::ExprPtr rhs = exprConverter_.convert(assign.right(), blockingEnv);
            writeTarget(assign.left(), rhs, blockingEnv, target);
            return;
        }

        // slang embeds the compound operator and an LValueReferenceExpression inside right().
        ir::ExprPtr lhsVal = exprConverter_.convert(assign.left(), blockingEnv);
        ConvertContext::LValueScope lvScope(ctx_, std::move(lhsVal));
        ir::ExprPtr rhs = exprConverter_.convert(assign.right(), blockingEnv);
        writeTarget(assign.left(), rhs, blockingEnv, target);
        return;
    }

    if (expr.kind == ast::ExpressionKind::UnaryOp) {
        const auto& u = expr.as<ast::UnaryExpression>();
        if (u.op == ast::UnaryOperator::Preincrement || u.op == ast::UnaryOperator::Postincrement ||
            u.op == ast::UnaryOperator::Predecrement || u.op == ast::UnaryOperator::Postdecrement) {
            ir::ExprPtr cur = exprConverter_.convert(u.operand(), blockingEnv);
            if (!cur->sort.isBV())
                throw ConvertError("increment/decrement requires a bit-vector operand");
            bool isInc = (u.op == ast::UnaryOperator::Preincrement ||
                          u.op == ast::UnaryOperator::Postincrement);
            ir::ExprPtr one = ir::mkBV(1, cur->sort.width, cur->sort.isSigned);
            ir::ExprPtr next =
                ir::mkExpr(isInc ? ir::Op::Add : ir::Op::Sub, cur->sort, {cur, one});
            writeTarget(u.operand(), next, blockingEnv, blockingEnv);
            return;
        }
    }

    if (expr.kind == ast::ExpressionKind::Call) {
        convertCallStatement(expr.as<ast::CallExpression>(), blockingEnv, nbaEnv, isSequential);
        return;
    }

    throw ConvertError("unsupported non-assignment expression statement");
}

void StmtConverter::convertExprStmt(const ast::ExpressionStatement& es,
                                    ConvertContext::Env& blockingEnv, ConvertContext::Env& nbaEnv,
                                    bool isSequential) {
    convertStepExpr(es.expr, blockingEnv, nbaEnv, isSequential);
}

void StmtConverter::convertConditional(const ast::ConditionalStatement& cs,
                                       ConvertContext::Env& blockingEnv,
                                       ConvertContext::Env& nbaEnv, const ir::ExprPtr& pathCond,
                                       bool isSequential, ReturnState* retState) {
    ir::ExprPtr cond = ir::mkTrue();
    for (const auto& c : cs.conditions) {
        if (c.pattern)
            throw ConvertError("pattern matching in if-conditions is not supported");
        cond = ir::mkAnd(cond, TypeConverter::toBool(exprConverter_.convert(*c.expr, blockingEnv)));
    }

    // Short-circuit compile-time constant conditions (enables `if (i > 0) ch[i-1]` in unrolled
    // loops and bounded recursive functions with constant base cases).
    if (auto cv = TypeConverter::tryEvalConstInt(cond)) {
        if (*cv != 0)
            convert(cs.ifTrue, blockingEnv, nbaEnv, pathCond, isSequential, {}, retState);
        else if (cs.ifFalse)
            convert(*cs.ifFalse, blockingEnv, nbaEnv, pathCond, isSequential, {}, retState);
        return;
    }

    ConvertContext::Env thenBlock = blockingEnv;
    exprConverter_.specializeEnvUnderCond(thenBlock, cond, /*assumedVal=*/true);
    ConvertContext::Env initThenBlock = thenBlock;
    ConvertContext::Env thenNba = nbaEnv;
    ReturnState thenRet;
    if (retState)
        thenRet = *retState;
    convert(cs.ifTrue, thenBlock, thenNba, ir::mkAnd(pathCond, cond), isSequential, {},
            retState ? &thenRet : nullptr);

    ConvertContext::Env elseBlock = blockingEnv;
    exprConverter_.specializeEnvUnderCond(elseBlock, cond, /*assumedVal=*/false);
    ConvertContext::Env initElseBlock = elseBlock;
    ConvertContext::Env elseNba = nbaEnv;
    ReturnState elseRet;
    if (retState)
        elseRet = *retState;
    if (cs.ifFalse) {
        convert(*cs.ifFalse, elseBlock, elseNba, ir::mkAnd(pathCond, ir::mkNot(cond)), isSequential,
                {}, retState ? &elseRet : nullptr);
    }

    mergeEnvs(cond, thenBlock, elseBlock, blockingEnv, blockingEnv, blockingEnv, &initThenBlock,
              &initElseBlock);
    if (isSequential)
        mergeEnvs(cond, thenNba, elseNba, nbaEnv, thenBlock, elseBlock);
    if (retState)
        mergeReturnState(cond, thenRet, elseRet, *retState);
}

void StmtConverter::convertCase(const ast::CaseStatement& cs, ConvertContext::Env& blockingEnv,
                                ConvertContext::Env& nbaEnv, const ir::ExprPtr& pathCond,
                                bool isSequential, ReturnState* retState) {
    WildcardMode mode = WildcardMode::None;
    switch (cs.condition) {
        case ast::CaseStatementCondition::Normal: break;
        case ast::CaseStatementCondition::WildcardJustZ: mode = WildcardMode::ZOnly; break;
        case ast::CaseStatementCondition::WildcardXOrZ:
        case ast::CaseStatementCondition::Inside: mode = WildcardMode::XAndZ; break;
    }
    ir::ExprPtr sel = exprConverter_.convert(cs.expr, blockingEnv);

    std::vector<CaseBranch> branches;
    for (const auto& grp : cs.items) {
        ir::ExprPtr match = ir::mkFalse();
        for (const auto* itemExpr : grp.expressions) {
            match = ir::mkOr(match, exprConverter_.matchItem(sel, *itemExpr, mode, blockingEnv));
        }
        branches.push_back({match, grp.stmt});
    }

    convertCaseBranches(branches, 0, cs.defaultCase, blockingEnv, nbaEnv, pathCond, isSequential,
                        retState);
}

void StmtConverter::convertCaseBranches(const std::vector<CaseBranch>& branches, size_t idx,
                                        const ast::Statement* defStmt,
                                        ConvertContext::Env& blockingEnv,
                                        ConvertContext::Env& nbaEnv, const ir::ExprPtr& pathCond,
                                        bool isSequential, ReturnState* retState) {
    if (idx >= branches.size()) {
        if (defStmt)
            convert(*defStmt, blockingEnv, nbaEnv, pathCond, isSequential, {}, retState);
        return;
    }

    const auto& br = branches[idx];
    if (auto cv = TypeConverter::tryEvalConstInt(br.cond)) {
        if (*cv != 0)
            convert(*br.stmt, blockingEnv, nbaEnv, pathCond, isSequential, {}, retState);
        else
            convertCaseBranches(branches, idx + 1, defStmt, blockingEnv, nbaEnv, pathCond,
                                isSequential, retState);
        return;
    }
    ConvertContext::Env thenBlock = blockingEnv;
    ConvertContext::Env thenNba = nbaEnv;
    ReturnState thenRet;
    if (retState)
        thenRet = *retState;
    convert(*br.stmt, thenBlock, thenNba, ir::mkAnd(pathCond, br.cond), isSequential, {},
            retState ? &thenRet : nullptr);

    ConvertContext::Env elseBlock = blockingEnv;
    ConvertContext::Env elseNba = nbaEnv;
    ReturnState elseRet;
    if (retState)
        elseRet = *retState;
    convertCaseBranches(branches, idx + 1, defStmt, elseBlock, elseNba,
                        ir::mkAnd(pathCond, ir::mkNot(br.cond)), isSequential,
                        retState ? &elseRet : nullptr);

    mergeEnvs(br.cond, thenBlock, elseBlock, blockingEnv, blockingEnv, blockingEnv);
    if (isSequential)
        mergeEnvs(br.cond, thenNba, elseNba, nbaEnv, thenBlock, elseBlock);
    if (retState)
        mergeReturnState(br.cond, thenRet, elseRet, *retState);
}

void StmtConverter::convertForLoop(const ast::ForLoopStatement& fl,
                                   ConvertContext::Env& blockingEnv, ConvertContext::Env& nbaEnv,
                                   const ir::ExprPtr& pathCond, bool isSequential,
                                   ReturnState* retState) {
    auto foldStepTarget = [&](const ast::Expression& stepExpr) {
        const ast::Expression* targetExpr = nullptr;
        if (stepExpr.kind == ast::ExpressionKind::Assignment) {
            targetExpr = &stepExpr.as<ast::AssignmentExpression>().left();
        } else if (stepExpr.kind == ast::ExpressionKind::UnaryOp) {
            targetExpr = &stepExpr.as<ast::UnaryExpression>().operand();
        }
        if (!targetExpr)
            return;
        if (auto rp = exprConverter_.tryResolvePath(*targetExpr, blockingEnv);
            rp && !rp->hasSlice) {
            ConvertContext::EnvKey key{rp->root, rp->unpackedPath};
            if (auto it = blockingEnv.find(key); it != blockingEnv.end() && it->second->sort.isBV()) {
                if (auto folded = TypeConverter::tryEvalConstInt(it->second)) {
                    it->second = ir::mkBV(static_cast<uint64_t>(*folded), it->second->sort.width,
                                          it->second->sort.isSigned);
                }
            }
        }
    };

    std::vector<ConvertContext::EnvKey> localLoopKeys;
    if (!fl.loopVars.empty()) {
        for (const auto* var : fl.loopVars) {
            if (!var)
                continue;
            auto sort = TypeConverter::typeToSort(var->getType());
            if (!sort)
                throw ConvertError("unsupported for-loop variable type: " + std::string(var->name));
            ir::ExprPtr initVal = var->getInitializer()
                                      ? TypeConverter::coerceSort(
                                            exprConverter_.convert(*var->getInitializer(),
                                                                   blockingEnv),
                                            *sort)
                                      : TypeConverter::defaultZero(*sort);
            if (auto folded = TypeConverter::tryEvalConstInt(initVal))
                initVal = ir::mkBV(static_cast<uint64_t>(*folded), sort->width, sort->isSigned);
            ConvertContext::EnvKey key{var, {}};
            blockingEnv[key] = std::move(initVal);
            localLoopKeys.push_back(std::move(key));
        }
    } else {
        for (const auto* initExpr : fl.initializers) {
            if (!initExpr)
                continue;
            convertStepExpr(*initExpr, blockingEnv, nbaEnv, isSequential);
            foldStepTarget(*initExpr);
        }
    }

    for (uint32_t iter = 0;; ++iter) {
        if (fl.stopExpr) {
            ir::ExprPtr condExpr =
                TypeConverter::toBool(exprConverter_.convert(*fl.stopExpr, blockingEnv));
            auto condVal = TypeConverter::tryEvalConstInt(condExpr);
            if (!condVal)
                throw ConvertError("for-loop condition must evaluate to a compile-time constant");
            if (*condVal == 0)
                break;
        }
        const uint32_t maxLoopIters = ctx_.options().maxLoopIterations;
        if (iter >= maxLoopIters) {
            throw ConvertError("for-loop exceeded maximum static unroll limit (" +
                               std::to_string(maxLoopIters) +
                               " iterations; configurable via max_loop_iterations)");
        }

        convertGuardedForReturn(fl.body, blockingEnv, nbaEnv, pathCond, isSequential, retState);
        if (retState) {
            if (auto r = retState->returned->constBool(); r && *r)
                break;
        }

        for (const auto* stepExpr : fl.steps) {
            if (!stepExpr)
                continue;
            convertStepExpr(*stepExpr, blockingEnv, nbaEnv, isSequential);
            foldStepTarget(*stepExpr);
        }
    }

    for (const auto& key : localLoopKeys)
        blockingEnv.erase(key);
}

void StmtConverter::convertForeachLoop(const ast::ForeachLoopStatement& fl,
                                       ConvertContext::Env& blockingEnv,
                                       ConvertContext::Env& nbaEnv, const ir::ExprPtr& pathCond,
                                       bool isSequential, ReturnState* retState) {
    if (fl.loopDims.empty()) {
        convertGuardedForReturn(fl.body, blockingEnv, nbaEnv, pathCond, isSequential, retState);
        return;
    }
    convertForeachDim(fl, 0, blockingEnv, nbaEnv, pathCond, isSequential, retState);
}

void StmtConverter::convertForeachDim(const ast::ForeachLoopStatement& fl, size_t dimIdx,
                                      ConvertContext::Env& blockingEnv, ConvertContext::Env& nbaEnv,
                                      const ir::ExprPtr& pathCond, bool isSequential,
                                      ReturnState* retState) {
    if (dimIdx >= fl.loopDims.size()) {
        convertGuardedForReturn(fl.body, blockingEnv, nbaEnv, pathCond, isSequential, retState);
        return;
    }

    const auto& dim = fl.loopDims[dimIdx];
    int32_t startIdx = 0;
    int32_t step = 1;
    uint32_t count = 0;

    if (dim.range.has_value()) {
        startIdx = dim.range->left;
        step = dim.range->isDescending() ? -1 : 1;
        count = dim.range->width();
    } else if (dimIdx == 0) {
        if (const auto* nv = fl.arrayRef.as_if<ast::ValueExpressionBase>()) {
            if (auto sz = ctx_.findDynamicArraySize(&nv->symbol)) {
                startIdx = 0;
                step = 1;
                count = *sz;
            } else {
                throw ConvertError("foreach over dynamic array with unknown size");
            }
        } else {
            throw ConvertError("foreach over non-symbol dynamic array is not supported");
        }
    } else {
        throw ConvertError("multi-dimensional dynamic foreach is not supported");
    }

    const uint32_t maxLoopIters = ctx_.options().maxLoopIterations;
    if (count > maxLoopIters) {
        throw ConvertError("foreach loop exceeded maximum static unroll limit (" +
                           std::to_string(maxLoopIters) +
                           " iterations; configurable via max_loop_iterations)");
    }

    int32_t idx = startIdx;
    for (uint32_t iter = 0; iter < count; ++iter, idx += step) {
        if (dim.loopVar) {
            blockingEnv[ConvertContext::EnvKey{dim.loopVar, {}}] =
                ir::mkBV(static_cast<uint64_t>(static_cast<int64_t>(idx)), 32, /*isSigned=*/true);
        }
        convertForeachDim(fl, dimIdx + 1, blockingEnv, nbaEnv, pathCond, isSequential, retState);
        if (retState) {
            if (auto r = retState->returned->constBool(); r && *r)
                break;
        }
    }

    if (dim.loopVar)
        blockingEnv.erase(ConvertContext::EnvKey{dim.loopVar, {}});
}

void StmtConverter::convertRepeatLoop(const ast::RepeatLoopStatement& rl,
                                      ConvertContext::Env& blockingEnv, ConvertContext::Env& nbaEnv,
                                      const ir::ExprPtr& pathCond, bool isSequential,
                                      ReturnState* retState) {
    auto cnt = exprConverter_.evalConstInt(rl.count, blockingEnv);
    if (!cnt)
        throw ConvertError("repeat-loop count must evaluate to a compile-time constant");
    if (*cnt < 0)
        return;
    const uint32_t maxLoopIters = ctx_.options().maxLoopIterations;
    if (static_cast<uint64_t>(*cnt) > maxLoopIters) {
        throw ConvertError("repeat-loop exceeded maximum static unroll limit (" +
                           std::to_string(maxLoopIters) +
                           " iterations; configurable via max_loop_iterations)");
    }

    for (int64_t i = 0; i < *cnt; ++i) {
        convertGuardedForReturn(rl.body, blockingEnv, nbaEnv, pathCond, isSequential, retState);
        if (retState) {
            if (auto r = retState->returned->constBool(); r && *r)
                break;
        }
    }
}

void StmtConverter::convertReturn(const ast::ReturnStatement& rs, ConvertContext::Env& blockingEnv,
                                  ReturnState* retState) {
    if (!retState)
        throw ConvertError("return statement outside user-defined function");

    if (rs.expr) {
        auto vals = exprConverter_.convertAggregate(*rs.expr, blockingEnv);
        if (vals.size() != retState->value.size())
            throw ConvertError("return value shape mismatch");
        for (size_t i = 0; i < retState->value.size(); ++i) {
            ir::Sort s = retState->value[i].second->sort;
            ir::ExprPtr v = TypeConverter::coerceSort(vals[i].second, s);
            retState->value[i].second = ir::mkIte(retState->returned, retState->value[i].second, v);
        }
    }
    retState->returned = ir::mkTrue();
}

} // namespace formalrnm::frontend
