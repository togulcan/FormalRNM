// SPDX-License-Identifier: MIT
//
// Constant folding, width reduction, algebraic simplification, and hash-consing of IR expressions.
#pragma once

#include "expr_interner.hpp"
#include "transition_system.hpp"

#include <unordered_map>
#include <vector>

namespace formalrnm::ir {

/// Simplifies expressions bottom-up. All results are interned, so equal results are the same node.
///
/// The rules are grouped by operator family, one source file per family under `simplify/`.
/// A rule receives operands that are already simplified and returns an interned node.
class IrSimplifier {
public:
    ExprPtr simplify(const ExprPtr& e);
    void simplify(TransitionSystem& ts);

    const ExprInterner& interner() const { return interner_; }

private:
    ExprPtr visit(const ExprPtr& e);

    /// Applies the rules for `op` to simplified operands.
    ExprPtr simplifyNode(Op op, Sort sort, const std::vector<ExprPtr>& args,
                         const Expr::Payload& payload = {});

    // arithmetic_rules.cpp
    ExprPtr simplifyNeg(Sort sort, const ExprPtr& a);
    ExprPtr simplifyAdd(Sort sort, const ExprPtr& l, const ExprPtr& r);
    ExprPtr simplifySub(Sort sort, const ExprPtr& l, const ExprPtr& r);
    ExprPtr simplifyMul(Sort sort, const ExprPtr& l, const ExprPtr& r);
    ExprPtr simplifyDiv(Sort sort, const ExprPtr& l, const ExprPtr& r);
    ExprPtr simplifyMod(Sort sort, const ExprPtr& l, const ExprPtr& r);
    ExprPtr simplifyIntToReal(const ExprPtr& a);

    // bitwise_rules.cpp
    ExprPtr simplifyBitNot(Sort sort, const ExprPtr& a);
    ExprPtr simplifyReduction(Op op, const ExprPtr& a);
    ExprPtr simplifyBitAnd(Sort sort, const ExprPtr& l, const ExprPtr& r);
    ExprPtr simplifyBitOr(Sort sort, const ExprPtr& l, const ExprPtr& r);
    ExprPtr simplifyBitXor(Sort sort, const ExprPtr& l, const ExprPtr& r);
    ExprPtr simplifyShift(Op op, Sort sort, const ExprPtr& l, const ExprPtr& r);

    // compare_rules.cpp
    ExprPtr simplifyCompare(Op op, const ExprPtr& lhs, const ExprPtr& rhs);
    ExprPtr narrowCompare(Op op, const ExprPtr& lhs, const ExprPtr& rhs);
    ExprPtr narrowCompareWithConst(Op op, Op extension, const ExprPtr& ext, const ExprPtr& cst,
                                   bool swapped);

    // logic_rules.cpp
    ExprPtr simplifyLogNot(const ExprPtr& a);
    ExprPtr simplifyLogAnd(const ExprPtr& l, const ExprPtr& r);
    ExprPtr simplifyLogOr(const ExprPtr& l, const ExprPtr& r);
    ExprPtr simplifyIte(Sort sort, ExprPtr c, ExprPtr t, ExprPtr f);
    ExprPtr pruneNestedIte(const ExprPtr& e, const ExprPtr& cond, bool assumedVal, int depthLimit);

    // width_rules.cpp
    ExprPtr narrowBV(const ExprPtr& e, Sort targetSort);
    ExprPtr simplifyResize(Op op, Sort targetSort, const ExprPtr& src);
    ExprPtr simplifyExtract(const ExprPtr& src, uint32_t hi, uint32_t lo);
    ExprPtr simplifyConcat(Sort sort, const std::vector<ExprPtr>& args);
    std::vector<ExprPtr> mergeConstParts(std::vector<ExprPtr> parts);

    ExprPtr makeBool(bool value) { return interner_.makeBV(value ? 1 : 0, 1); }
    ExprPtr makeZero(const Sort& sort);

    ExprInterner interner_;
    // Keyed by address, so the expressions passed in must stay alive: `roots_` owns them.
    std::unordered_map<const Expr*, ExprPtr> cache_;
    std::vector<ExprPtr> roots_;
};

/// Simplifies and hash-conses all expressions in `ts` in place.
void simplify(TransitionSystem& ts);

} // namespace formalrnm::ir
