// SPDX-License-Identifier: MIT
#include "stmt_converter.hpp"

#include "assertion_converter.hpp"
#include "convert.hpp"
#include "expr_converter.hpp"
#include "type_converter.hpp"

#include <slang/ast/Expression.h>
#include <slang/ast/Statement.h>
#include <slang/ast/expressions/AssignmentExpressions.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/expressions/SelectExpressions.h>
#include <slang/ast/statements/ConditionalStatements.h>
#include <slang/ast/statements/MiscStatements.h>
#include <slang/ast/symbols/BlockSymbols.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/Type.h>

namespace formalrnm::frontend {

namespace ast = slang::ast;

StmtConverter::StmtConverter(ConvertContext& ctx, ExprConverter& exprConverter,
                             AssertionConverter& assertionConverter) :
    AstConverterBase(ctx), exprConverter_(exprConverter),
    assertionConverter_(assertionConverter) {}

void StmtConverter::writeTarget(const ast::Expression& lhs, const ir::ExprPtr& rhs,
                                ConvertContext::Env& blockingEnv, ConvertContext::Env& targetEnv) {
    switch (lhs.kind) {
        case ast::ExpressionKind::NamedValue:
        case ast::ExpressionKind::HierarchicalValue: {
            const auto& nv = lhs.as<ast::ValueExpressionBase>();
            auto sort = TypeConverter::typeToSort(nv.symbol.getType());
            if (!sort)
                throw ConvertError("unsupported LHS variable type: " + std::string(nv.symbol.name));
            targetEnv[&nv.symbol] = TypeConverter::coerceSort(rhs, *sort);
            return;
        }
        case ast::ExpressionKind::ElementSelect: {
            const auto& sel = lhs.as<ast::ElementSelectExpression>();
            const auto* nv = sel.value().as_if<ast::ValueExpressionBase>();
            if (!nv)
                throw ConvertError("unsupported element-select LHS in procedural block");
            auto idx = ctx_.evalConstInt(sel.selector());
            if (!idx)
                throw ConvertError("non-constant element-select index on procedural LHS");
            auto bit = static_cast<uint32_t>(
                sel.value().type->getFixedRange().translateIndex(static_cast<int32_t>(*idx)));
            ir::ExprPtr cur = targetEnv.contains(&nv->symbol)
                                  ? targetEnv[&nv->symbol]
                                  : ctx_.readSymbol(nv->symbol, blockingEnv);
            targetEnv[&nv->symbol] =
                TypeConverter::replaceSlice(cur, cur->sort.width, bit, bit, rhs);
            return;
        }
        case ast::ExpressionKind::RangeSelect: {
            const auto& sel = lhs.as<ast::RangeSelectExpression>();
            const auto* nv = sel.value().as_if<ast::ValueExpressionBase>();
            if (!nv)
                throw ConvertError("unsupported range-select LHS in procedural block");
            auto [hi, lo] = ctx_.evalRangeBounds(sel);
            ir::ExprPtr cur = targetEnv.contains(&nv->symbol)
                                  ? targetEnv[&nv->symbol]
                                  : ctx_.readSymbol(nv->symbol, blockingEnv);
            targetEnv[&nv->symbol] =
                TypeConverter::replaceSlice(cur, cur->sort.width, hi, lo, rhs);
            return;
        }
        default:
            throw ConvertError("unsupported procedural assignment LHS kind");
    }
}

void StmtConverter::mergeEnvs(const ir::ExprPtr& cond, const ConvertContext::Env& thenEnv,
                              const ConvertContext::Env& elseEnv, ConvertContext::Env& outEnv,
                              const ConvertContext::Env& fallbackReadEnv) {
    std::vector<const ast::Symbol*> keys;
    for (const auto& [k, _] : thenEnv)
        keys.push_back(k);
    for (const auto& [k, _] : elseEnv) {
        if (!thenEnv.contains(k))
            keys.push_back(k);
    }

    for (const auto* sym : keys) {
        auto lookup = [&](const ConvertContext::Env& e) -> ir::ExprPtr {
            if (auto it = e.find(sym); it != e.end())
                return it->second;
            if (auto it = outEnv.find(sym); it != outEnv.end())
                return it->second;
            if (auto it = fallbackReadEnv.find(sym); it != fallbackReadEnv.end())
                return it->second;
            if (auto id = ctx_.findSignal(sym))
                return ts().ref(*id);
            auto sort = TypeConverter::typeToSort(sym->as<ast::ValueSymbol>().getType());
            return TypeConverter::defaultZero(*sort);
        };

        ir::ExprPtr tVal = lookup(thenEnv);
        ir::ExprPtr fVal = lookup(elseEnv);
        ir::Sort targetSort = tVal->sort;
        outEnv[sym] = ir::mkIte(cond, tVal, TypeConverter::coerceSort(fVal, targetSort));
    }
}

void StmtConverter::convert(const ast::Statement& stmt, ConvertContext::Env& blockingEnv,
                            ConvertContext::Env& nbaEnv, const ir::ExprPtr& pathCond,
                            bool isSequential, const std::string& label) {
    switch (stmt.kind) {
        case ast::StatementKind::Empty:
            return;

        case ast::StatementKind::List: {
            for (const auto* child : stmt.as<ast::StatementList>().list) {
                if (child)
                    convert(*child, blockingEnv, nbaEnv, pathCond, isSequential);
            }
            return;
        }

        case ast::StatementKind::Block: {
            const auto& blk = stmt.as<ast::BlockStatement>();
            std::string blkLabel = label;
            if (blk.blockSymbol && !blk.blockSymbol->name.empty())
                blkLabel = std::string(blk.blockSymbol->name);
            convert(blk.body, blockingEnv, nbaEnv, pathCond, isSequential, blkLabel);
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
                               isSequential);
            return;

        case ast::StatementKind::Case:
            convertCase(stmt.as<ast::CaseStatement>(), blockingEnv, nbaEnv, pathCond, isSequential);
            return;

        case ast::StatementKind::ImmediateAssertion:
            assertionConverter_.convertImmediate(stmt.as<ast::ImmediateAssertionStatement>(),
                                                 blockingEnv, pathCond, label);
            return;

        case ast::StatementKind::ConcurrentAssertion:
            assertionConverter_.convertConcurrent(stmt.as<ast::ConcurrentAssertionStatement>(),
                                                  label);
            return;

        case ast::StatementKind::Timed:
            convert(stmt.as<ast::TimedStatement>().stmt, blockingEnv, nbaEnv, pathCond,
                    isSequential, label);
            return;

        default:
            throw ConvertError("unsupported statement kind in FormalRNM subset");
    }
}

void StmtConverter::convertVarDecl(const ast::VariableDeclStatement& decl,
                                   ConvertContext::Env& blockingEnv) {
    auto sort = TypeConverter::typeToSort(decl.symbol.getType());
    if (!sort)
        throw ConvertError("unsupported local variable type: " + std::string(decl.symbol.name));
    if (const auto* init = decl.symbol.getInitializer())
        blockingEnv[&decl.symbol] =
            TypeConverter::coerceSort(exprConverter_.convert(*init, blockingEnv), *sort);
    else
        blockingEnv[&decl.symbol] = TypeConverter::defaultZero(*sort);
}

void StmtConverter::convertExprStmt(const ast::ExpressionStatement& es,
                                    ConvertContext::Env& blockingEnv, ConvertContext::Env& nbaEnv,
                                    bool isSequential) {
    if (es.expr.kind != ast::ExpressionKind::Assignment)
        throw ConvertError("unsupported non-assignment expression statement");
    const auto& assign = es.expr.as<ast::AssignmentExpression>();
    ir::ExprPtr rhs;
    if (assign.isCompound()) {
        // slang embeds the compound operator and an LValueReferenceExpression inside right().
        ir::ExprPtr lhsVal = exprConverter_.convert(assign.left(), blockingEnv);
        ConvertContext::LValueScope lvScope(ctx_, std::move(lhsVal));
        rhs = exprConverter_.convert(assign.right(), blockingEnv);
    } else {
        rhs = exprConverter_.convert(assign.right(), blockingEnv);
    }
    ConvertContext::Env& target = (assign.isNonBlocking() && isSequential) ? nbaEnv : blockingEnv;
    writeTarget(assign.left(), rhs, blockingEnv, target);
}

void StmtConverter::convertConditional(const ast::ConditionalStatement& cs,
                                       ConvertContext::Env& blockingEnv,
                                       ConvertContext::Env& nbaEnv, const ir::ExprPtr& pathCond,
                                       bool isSequential) {
    ir::ExprPtr cond = ir::mkTrue();
    for (const auto& c : cs.conditions) {
        if (c.pattern)
            throw ConvertError("pattern matching in if-conditions is not supported");
        cond = ir::mkAnd(cond, TypeConverter::toBool(exprConverter_.convert(*c.expr, blockingEnv)));
    }

    ConvertContext::Env thenBlock = blockingEnv;
    ConvertContext::Env thenNba = nbaEnv;
    convert(cs.ifTrue, thenBlock, thenNba, ir::mkAnd(pathCond, cond), isSequential);

    ConvertContext::Env elseBlock = blockingEnv;
    ConvertContext::Env elseNba = nbaEnv;
    if (cs.ifFalse) {
        convert(*cs.ifFalse, elseBlock, elseNba, ir::mkAnd(pathCond, ir::mkNot(cond)),
                isSequential);
    }

    mergeEnvs(cond, thenBlock, elseBlock, blockingEnv, blockingEnv);
    if (isSequential)
        mergeEnvs(cond, thenNba, elseNba, nbaEnv, blockingEnv);
}

void StmtConverter::convertCase(const ast::CaseStatement& cs, ConvertContext::Env& blockingEnv,
                                ConvertContext::Env& nbaEnv, const ir::ExprPtr& pathCond,
                                bool isSequential) {
    ir::ExprPtr sel = exprConverter_.convert(cs.expr, blockingEnv);

    std::vector<CaseBranch> branches;
    for (const auto& grp : cs.items) {
        ir::ExprPtr match = ir::mkFalse();
        for (const auto* itemExpr : grp.expressions) {
            ir::ExprPtr iv =
                TypeConverter::coerceSort(exprConverter_.convert(*itemExpr, blockingEnv), sel->sort);
            match = ir::mkOr(match, ir::mkExpr(ir::Op::Eq, ir::Sort::boolean(), {sel, iv}));
        }
        branches.push_back({match, grp.stmt});
    }

    convertCaseBranches(branches, 0, cs.defaultCase, blockingEnv, nbaEnv, pathCond, isSequential);
}

void StmtConverter::convertCaseBranches(const std::vector<CaseBranch>& branches, size_t idx,
                                        const ast::Statement* defStmt,
                                        ConvertContext::Env& blockingEnv,
                                        ConvertContext::Env& nbaEnv, const ir::ExprPtr& pathCond,
                                        bool isSequential) {
    if (idx >= branches.size()) {
        if (defStmt)
            convert(*defStmt, blockingEnv, nbaEnv, pathCond, isSequential);
        return;
    }

    const auto& br = branches[idx];
    ConvertContext::Env thenBlock = blockingEnv;
    ConvertContext::Env thenNba = nbaEnv;
    convert(*br.stmt, thenBlock, thenNba, ir::mkAnd(pathCond, br.cond), isSequential);

    ConvertContext::Env elseBlock = blockingEnv;
    ConvertContext::Env elseNba = nbaEnv;
    convertCaseBranches(branches, idx + 1, defStmt, elseBlock, elseNba,
                        ir::mkAnd(pathCond, ir::mkNot(br.cond)), isSequential);

    mergeEnvs(br.cond, thenBlock, elseBlock, blockingEnv, blockingEnv);
    if (isSequential)
        mergeEnvs(br.cond, thenNba, elseNba, nbaEnv, blockingEnv);
}

} // namespace formalrnm::frontend
