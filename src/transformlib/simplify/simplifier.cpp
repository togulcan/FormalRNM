// SPDX-License-Identifier: MIT
//
// Traversal and dispatch. The rules themselves live in the *_rules.cpp files.
#include "ir_simplify.hpp"

namespace formalrnm::ir {

ExprPtr IrSimplifier::simplifyNode(Op op, Sort sort, const std::vector<ExprPtr>& args,
                                   const Expr::Payload& payload) {
    switch (op) {
        case Op::ConstBV:
        case Op::ConstReal:
        case Op::Var: return interner_.make(op, sort, {}, payload);

        case Op::BitNot: return simplifyBitNot(sort, args[0]);
        case Op::Neg: return simplifyNeg(sort, args[0]);
        case Op::LogNot: return simplifyLogNot(args[0]);
        case Op::RedAnd:
        case Op::RedOr:
        case Op::RedXor: return simplifyReduction(op, args[0]);

        case Op::Add: return simplifyAdd(sort, args[0], args[1]);
        case Op::Sub: return simplifySub(sort, args[0], args[1]);
        case Op::Mul: return simplifyMul(sort, args[0], args[1]);
        case Op::Div: return simplifyDiv(sort, args[0], args[1]);
        case Op::Mod: return simplifyMod(sort, args[0], args[1]);

        case Op::BitAnd: return simplifyBitAnd(sort, args[0], args[1]);
        case Op::BitOr: return simplifyBitOr(sort, args[0], args[1]);
        case Op::BitXor: return simplifyBitXor(sort, args[0], args[1]);
        case Op::Shl:
        case Op::LShr:
        case Op::AShr: return simplifyShift(op, sort, args[0], args[1]);

        case Op::Eq:
        case Op::Ne:
        case Op::Lt:
        case Op::Le:
        case Op::Gt:
        case Op::Ge: return simplifyCompare(op, args[0], args[1]);

        case Op::LogAnd: return simplifyLogAnd(args[0], args[1]);
        case Op::LogOr: return simplifyLogOr(args[0], args[1]);
        case Op::Ite: return simplifyIte(sort, args[0], args[1], args[2]);

        case Op::Concat: return simplifyConcat(sort, args);
        case Op::Extract: {
            const auto& range = std::get<SliceRange>(payload);
            return simplifyExtract(args[0], range.hi, range.lo);
        }
        case Op::ZExt:
        case Op::SExt: return simplifyResize(op, sort, args[0]);

        case Op::IntToReal: return simplifyIntToReal(args[0]);
        case Op::RealToIntRound:
        case Op::RealToIntTrunc: return interner_.make(op, sort, {args[0]});
    }
    return interner_.make(op, sort, args, payload);
}

ExprPtr IrSimplifier::makeZero(const Sort& sort) {
    return sort.isReal() ? interner_.makeReal("0.0")
                         : interner_.makeBV(0, sort.width, sort.isSigned);
}

ExprPtr IrSimplifier::simplify(const ExprPtr& e) {
    roots_.push_back(e);
    return visit(e);
}

ExprPtr IrSimplifier::visit(const ExprPtr& e) {
    if (!e)
        return nullptr;
    if (auto it = cache_.find(e.get()); it != cache_.end())
        return it->second;

    std::vector<ExprPtr> simpArgs;
    simpArgs.reserve(e->args.size());
    for (const auto& a : e->args)
        simpArgs.push_back(visit(a));

    ExprPtr res = simplifyNode(e->op, e->sort, simpArgs, e->payload);
    cache_.emplace(e.get(), res);
    return res;
}

void IrSimplifier::simplify(TransitionSystem& ts) {
    ts.forEachExpr([this](ExprPtr& e) { e = simplify(e); });
}

void simplify(TransitionSystem& ts) {
    IrSimplifier().simplify(ts);
}

} // namespace formalrnm::ir
