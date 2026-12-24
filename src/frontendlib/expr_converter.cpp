// SPDX-License-Identifier: MIT
#include "expr_converter.hpp"

#include "convert.hpp"
#include "ir_simplify.hpp"
#include "stmt_converter.hpp"
#include "type_converter.hpp"

#include <slang/ast/EvalContext.h>
#include <slang/ast/Expression.h>
#include <slang/ast/expressions/AssignmentExpressions.h>
#include <slang/ast/expressions/CallExpression.h>
#include <slang/ast/expressions/ConversionExpression.h>
#include <slang/ast/expressions/LiteralExpressions.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/expressions/OperatorExpressions.h>
#include <slang/ast/expressions/SelectExpressions.h>
#include <slang/ast/symbols/InstanceSymbols.h>
#include <slang/ast/symbols/ParameterSymbols.h>
#include <slang/ast/symbols/SubroutineSymbols.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/AllTypes.h>
#include <slang/ast/types/Type.h>
#include <slang/numeric/ConstantValue.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace formalrnm::frontend {

namespace ast = slang::ast;

namespace {

constexpr size_t kMaxConstIteDistributeNodes = 128;
constexpr size_t kMaxSymIteDistributeNodes = 16;
constexpr size_t kMaxSpecializeBudget = 2048;
/// Most elements that an index computed at run time may choose between.
constexpr int64_t kMaxDynamicChoices = 1024;

bool isPureConstReal(const ir::ExprPtr& e) {
    if (!e || !e->sort.isReal())
        return false;
    switch (e->op) {
        case ir::Op::ConstReal: return true;
        case ir::Op::Neg: return e->args.size() == 1 && isPureConstReal(e->args[0]);
        case ir::Op::Add:
        case ir::Op::Sub:
        case ir::Op::Mul:
        case ir::Op::Div:
            return e->args.size() == 2 && isPureConstReal(e->args[0]) &&
                   isPureConstReal(e->args[1]);
        default: return false;
    }
}

/// Exact sign (-1, 0, +1) of a pure-constant Real expression without floating-point rounding.
std::optional<int> exactConstRealSign(const ir::ExprPtr& e) {
    if (!e || !e->sort.isReal())
        return std::nullopt;
    switch (e->op) {
        case ir::Op::ConstReal: {
            if (auto r = ir::parseSmallReal(e->text()))
                return (r->num > 0) ? 1 : (r->num < 0 ? -1 : 0);
            const std::string& s = e->text();
            if (s.empty())
                return std::nullopt;
            size_t pos = 0;
            bool neg = false;
            if (s[pos] == '-') {
                neg = true;
                ++pos;
            } else if (s[pos] == '+') {
                ++pos;
            }
            bool anyNonZero = false;
            bool anyDigit = false;
            for (; pos < s.size(); ++pos) {
                char c = s[pos];
                if (c == 'e' || c == 'E')
                    break;
                if (c >= '1' && c <= '9') {
                    anyNonZero = true;
                    anyDigit = true;
                } else if (c == '0') {
                    anyDigit = true;
                } else if (c != '.') {
                    return std::nullopt;
                }
            }
            if (!anyDigit)
                return std::nullopt;
            if (!anyNonZero)
                return 0;
            return neg ? -1 : 1;
        }
        case ir::Op::Neg: {
            auto s = exactConstRealSign(e->args[0]);
            return s ? std::optional<int>(-*s) : std::nullopt;
        }
        case ir::Op::Add: {
            auto a = exactConstRealSign(e->args[0]);
            auto b = exactConstRealSign(e->args[1]);
            if (!a || !b)
                return std::nullopt;
            if (*a == 0) return *b;
            if (*b == 0) return *a;
            if (*a == *b) return *a;
            return std::nullopt;
        }
        case ir::Op::Mul:
        case ir::Op::Div: {
            auto a = exactConstRealSign(e->args[0]);
            auto b = exactConstRealSign(e->args[1]);
            if (!a || !b)
                return std::nullopt;
            if (e->op == ir::Op::Div && *b == 0)
                return std::nullopt;
            if (*a == 0 || *b == 0)
                return 0;
            return (*a) * (*b);
        }
        default:
            return std::nullopt;
    }
}

/// Follows pure pass-through Wire aliases (e.g. child module input port `u_bit.en -> dac_en`)
/// so identical conditions across generated child instances merge into a single ITE.
ir::ExprPtr peelWireAlias(const ir::TransitionSystem& ts, ir::ExprPtr e) {
    for (int hop = 0; hop < 16 && e && e->op == ir::Op::Var; ++hop) {
        if (e->var() >= ts.signals.size())
            break;
        const auto& sig = ts.signals[e->var()];
        if (sig.kind != ir::SignalKind::Wire || !sig.def)
            break;
        if (sig.def->op != ir::Op::Var && sig.def->op != ir::Op::LogNot)
            break;
        e = sig.def;
    }
    return e;
}

bool sameCondViaAliases(const ir::TransitionSystem& ts, const ir::ExprPtr& a,
                        const ir::ExprPtr& b) {
    if (ir::exprSameCond(a, b))
        return true;
    ir::ExprPtr pa = peelWireAlias(ts, a);
    ir::ExprPtr pb = peelWireAlias(ts, b);
    if (ir::exprSameCond(pa, pb))
        return true;
    if (pa && pb && pa->op == ir::Op::LogNot && pb->op == ir::Op::LogNot &&
        pa->args.size() == 1 && pb->args.size() == 1) {
        return sameCondViaAliases(ts, pa->args[0], pb->args[0]);
    }
    if (pa && pb && pa->op == ir::Op::Extract && pb->op == ir::Op::Extract &&
        pa->args.size() == 1 && pb->args.size() == 1 && pa->slice() == pb->slice()) {
        return sameCondViaAliases(ts, pa->args[0], pb->args[0]);
    }
    return false;
}

bool checkIteTreeSize(const ir::ExprPtr& e, bool requireConstLeaves, size_t maxIteNodes,
                      std::unordered_set<const ir::Expr*>& seenIte) {
    if (!e)
        return false;
    if (e->op != ir::Op::Ite)
        return !requireConstLeaves || isPureConstReal(e);
    if (!seenIte.insert(e.get()).second)
        return true;
    if (seenIte.size() > maxIteNodes)
        return false;
    return checkIteTreeSize(e->args[1], requireConstLeaves, maxIteNodes, seenIte) &&
           checkIteTreeSize(e->args[2], requireConstLeaves, maxIteNodes, seenIte);
}

bool isBoundedConstRealIteTree(const ir::ExprPtr& e, size_t maxIteNodes) {
    if (!e || e->op != ir::Op::Ite)
        return false;
    std::unordered_set<const ir::Expr*> seen;
    return checkIteTreeSize(e, /*requireConstLeaves=*/true, maxIteNodes, seen);
}

bool isBoundedIteSpine(const ir::ExprPtr& e, size_t maxIteNodes) {
    if (!e || e->op != ir::Op::Ite)
        return false;
    std::unordered_set<const ir::Expr*> seen;
    return checkIteTreeSize(e, /*requireConstLeaves=*/false, maxIteNodes, seen);
}

ir::ExprPtr mkRealBinOp(const ir::TransitionSystem& ts, ir::Op op, const ir::ExprPtr& l,
                        const ir::ExprPtr& r, const ir::Sort& outSort);

ir::ExprPtr distributeLeftIte(const ir::TransitionSystem& ts, ir::Op op, const ir::ExprPtr& l,
                              const ir::ExprPtr& r, const ir::Sort& outSort,
                              std::unordered_map<const ir::Expr*, ir::ExprPtr>& memo,
                              std::unordered_map<std::string, ir::ExprPtr>& leafCache) {
    if (l->op != ir::Op::Ite) {
        if (l->op == ir::Op::ConstReal) {
            if (auto it = leafCache.find(l->text()); it != leafCache.end())
                return it->second;
            ir::ExprPtr res = mkRealBinOp(ts, op, l, r, outSort);
            leafCache.emplace(l->text(), res);
            return res;
        }
        return mkRealBinOp(ts, op, l, r, outSort);
    }
    if (auto it = memo.find(l.get()); it != memo.end())
        return it->second;
    ir::ExprPtr cond = peelWireAlias(ts, l->args[0]);
    ir::ExprPtr t = distributeLeftIte(ts, op, l->args[1], r, outSort, memo, leafCache);
    ir::ExprPtr f = distributeLeftIte(ts, op, l->args[2], r, outSort, memo, leafCache);
    ir::ExprPtr res = ir::mkIte(std::move(cond), std::move(t), std::move(f));
    memo.emplace(l.get(), res);
    return res;
}

ir::ExprPtr distributeRightIte(const ir::TransitionSystem& ts, ir::Op op, const ir::ExprPtr& l,
                               const ir::ExprPtr& r, const ir::Sort& outSort,
                               std::unordered_map<const ir::Expr*, ir::ExprPtr>& memo,
                               std::unordered_map<std::string, ir::ExprPtr>& leafCache) {
    if (r->op != ir::Op::Ite) {
        if (r->op == ir::Op::ConstReal) {
            if (auto it = leafCache.find(r->text()); it != leafCache.end())
                return it->second;
            ir::ExprPtr res = mkRealBinOp(ts, op, l, r, outSort);
            leafCache.emplace(r->text(), res);
            return res;
        }
        return mkRealBinOp(ts, op, l, r, outSort);
    }
    if (auto it = memo.find(r.get()); it != memo.end())
        return it->second;
    ir::ExprPtr cond = peelWireAlias(ts, r->args[0]);
    ir::ExprPtr t = distributeRightIte(ts, op, l, r->args[1], outSort, memo, leafCache);
    ir::ExprPtr f = distributeRightIte(ts, op, l, r->args[2], outSort, memo, leafCache);
    ir::ExprPtr res = ir::mkIte(std::move(cond), std::move(t), std::move(f));
    memo.emplace(r.get(), res);
    return res;
}

/// Exact algebraic simplification & ITE-linearization for Real binary ops.
/// Eliminates dead `/0` branches and keeps constant-resistance EEnet resolution in QF_LRA.
ir::ExprPtr mkRealBinOp(const ir::TransitionSystem& ts, ir::Op op, const ir::ExprPtr& l,
                        const ir::ExprPtr& r, const ir::Sort& outSort) {
    // 1. Exact overflow-safe rational folding on two ConstReal operands.
    if (l->op == ir::Op::ConstReal && r->op == ir::Op::ConstReal) {
        if (auto la = ir::parseSmallReal(l->text()), rb = ir::parseSmallReal(r->text()); la && rb) {
            if (outSort.isReal()) {
                std::optional<ir::SmallRat> folded;
                if (op == ir::Op::Add)
                    folded = ir::addSmallRat(*la, *rb);
                else if (op == ir::Op::Sub)
                    folded = ir::subSmallRat(*la, *rb);
                else if (op == ir::Op::Mul)
                    folded = ir::mulSmallRat(*la, *rb);
                else if (op == ir::Op::Div)
                    folded = ir::divSmallRat(*la, *rb); // nullopt if rb == 0
                if (folded)
                    return ir::mkReal(ir::formatSmallRat(*folded));
            } else if (outSort == ir::Sort::boolean()) {
                if (auto c = ir::cmpSmallRat(*la, *rb)) {
                    bool res = false;
                    if (op == ir::Op::Eq) res = (*c == 0);
                    else if (op == ir::Op::Ne) res = (*c != 0);
                    else if (op == ir::Op::Lt) res = (*c < 0);
                    else if (op == ir::Op::Le) res = (*c <= 0);
                    else if (op == ir::Op::Gt) res = (*c > 0);
                    else if (op == ir::Op::Ge) res = (*c >= 0);
                    else return ir::mkExpr(op, outSort, {l, r});
                    return res ? ir::mkTrue() : ir::mkFalse();
                }
            }
        }
    }

    auto ls = exactConstRealSign(l);
    auto rs = exactConstRealSign(r);

    // 2. Exact arithmetic identities with 0.0 and 1.0, and constant-divisor reciprocal mul.
    if (op == ir::Op::Add) {
        if (ls && *ls == 0) return r;
        if (rs && *rs == 0) return l;
    } else if (op == ir::Op::Sub) {
        if (rs && *rs == 0) return l;
        if (l == r) return ir::mkReal("0.0");
    } else if (op == ir::Op::Mul) {
        if ((ls && *ls == 0) || (rs && *rs == 0))
            return ir::mkReal("0.0");
        if (l->op == ir::Op::ConstReal) {
            if (auto la = ir::parseSmallReal(l->text()); la && la->num == 1 && la->den == 1)
                return r;
        }
        if (r->op == ir::Op::ConstReal) {
            if (auto rb = ir::parseSmallReal(r->text()); rb && rb->num == 1 && rb->den == 1)
                return l;
        }
        // Fold associative constant real scaling: `(x * c1) * c2 -> x * (c1 * c2)`.
        if (r->op == ir::Op::ConstReal && l->op == ir::Op::Mul && l->args.size() == 2) {
            if (l->args[1]->op == ir::Op::ConstReal) {
                if (auto c1 = ir::parseSmallReal(l->args[1]->text()),
                    c2 = ir::parseSmallReal(r->text());
                    c1 && c2) {
                    if (auto prod = ir::mulSmallRat(*c1, *c2)) {
                        return mkRealBinOp(ts, ir::Op::Mul, l->args[0],
                                           ir::mkReal(ir::formatSmallRat(*prod)), outSort);
                    }
                }
            } else if (l->args[0]->op == ir::Op::ConstReal) {
                if (auto c1 = ir::parseSmallReal(l->args[0]->text()),
                    c2 = ir::parseSmallReal(r->text());
                    c1 && c2) {
                    if (auto prod = ir::mulSmallRat(*c1, *c2)) {
                        return mkRealBinOp(ts, ir::Op::Mul, l->args[1],
                                           ir::mkReal(ir::formatSmallRat(*prod)), outSort);
                    }
                }
            }
        }
    } else if (op == ir::Op::Div) {
        if (ls && *ls == 0 && rs && *rs != 0)
            return ir::mkReal("0.0");
        if (r->op == ir::Op::ConstReal) {
            if (auto rb = ir::parseSmallReal(r->text()); rb && rb->num != 0) {
                if (rb->num == 1 && rb->den == 1)
                    return l;
                if (auto inv = ir::divSmallRat(ir::SmallRat{1, 1}, *rb)) {
                    return mkRealBinOp(ts, ir::Op::Mul, l, ir::mkReal(ir::formatSmallRat(*inv)),
                                       outSort);
                }
            }
        }
    }

    // 3. Exact constant-vs-zero comparison folding (e.g. `R_i > 0.0`, `0.0 > 0.0`, `g_sum > 0.0`).
    if (outSort == ir::Sort::boolean() && ls && rs && (*ls == 0 || *rs == 0)) {
        int diff = *ls - *rs; // exact ordering since at least one operand is 0
        bool res = false;
        if (op == ir::Op::Eq) res = (diff == 0);
        else if (op == ir::Op::Ne) res = (diff != 0);
        else if (op == ir::Op::Lt) res = (diff < 0);
        else if (op == ir::Op::Le) res = (diff <= 0);
        else if (op == ir::Op::Gt) res = (diff > 0);
        else if (op == ir::Op::Ge) res = (diff >= 0);
        else return ir::mkExpr(op, outSort, {l, r});
        return res ? ir::mkTrue() : ir::mkFalse();
    }

    // 4. Merge two ITEs with the exact same condition (or pass-through wire alias).
    if (l->op == ir::Op::Ite && r->op == ir::Op::Ite &&
        sameCondViaAliases(ts, l->args[0], r->args[0])) {
        ir::ExprPtr cond = peelWireAlias(ts, l->args[0]);
        return ir::mkIte(cond, mkRealBinOp(ts, op, l->args[1], r->args[1], outSort),
                         mkRealBinOp(ts, op, l->args[2], r->args[2], outSort));
    }

    // 5. Distribute pure-constant Real operand into a bounded ITE tree (memoized DAG walk).
    if (l->op == ir::Op::Ite && isPureConstReal(r) &&
        (isBoundedConstRealIteTree(l, kMaxConstIteDistributeNodes) ||
         isBoundedIteSpine(l, kMaxSymIteDistributeNodes))) {
        std::unordered_map<const ir::Expr*, ir::ExprPtr> memo;
        std::unordered_map<std::string, ir::ExprPtr> leafCache;
        return distributeLeftIte(ts, op, l, r, outSort, memo, leafCache);
    }
    if (r->op == ir::Op::Ite && isPureConstReal(l) &&
        (isBoundedConstRealIteTree(r, kMaxConstIteDistributeNodes) ||
         isBoundedIteSpine(r, kMaxSymIteDistributeNodes))) {
        std::unordered_map<const ir::Expr*, ir::ExprPtr> memo;
        std::unordered_map<std::string, ir::ExprPtr> leafCache;
        return distributeRightIte(ts, op, l, r, outSort, memo, leafCache);
    }

    // 6. Linearize Real Div / Mul over a bounded constant-leaf ITE tree (`i_sum / g_sum`,
    //    `vin * gain_ite`), keeping multi-driver EEnet resolution and switched-gain paths in QF_LRA.
    if ((op == ir::Op::Div || op == ir::Op::Mul) && r->op == ir::Op::Ite &&
        isBoundedConstRealIteTree(r, kMaxConstIteDistributeNodes)) {
        std::unordered_map<const ir::Expr*, ir::ExprPtr> memo;
        std::unordered_map<std::string, ir::ExprPtr> leafCache;
        return distributeRightIte(ts, op, l, r, outSort, memo, leafCache);
    }
    if (op == ir::Op::Mul && l->op == ir::Op::Ite &&
        isBoundedConstRealIteTree(l, kMaxConstIteDistributeNodes)) {
        std::unordered_map<const ir::Expr*, ir::ExprPtr> memo;
        std::unordered_map<std::string, ir::ExprPtr> leafCache;
        return distributeLeftIte(ts, op, l, r, outSort, memo, leafCache);
    }

    return ir::mkExpr(op, outSort, {l, r});
}

struct CondFact {
    ir::ExprPtr atom;
    bool value = true;
};

bool isAtomicGuardExpr(const ir::ExprPtr& e) {
    if (!e || e->sort != ir::Sort::boolean())
        return false;
    if (e->op == ir::Op::Var)
        return true;
    if (e->op == ir::Op::Extract && e->args.size() == 1 && e->args[0]->op == ir::Op::Var)
        return true;
    return false;
}

void collectCondFacts(const ir::TransitionSystem& ts, const ir::ExprPtr& cond, bool assumedVal,
                      std::vector<CondFact>& facts) {
    if (!cond || facts.size() >= 16)
        return;
    if (cond->op == ir::Op::LogNot && cond->args.size() == 1 &&
        cond->args[0]->sort == ir::Sort::boolean()) {
        collectCondFacts(ts, cond->args[0], !assumedVal, facts);
        return;
    }
    if (assumedVal && cond->op == ir::Op::LogAnd && cond->args.size() == 2) {
        collectCondFacts(ts, cond->args[0], true, facts);
        collectCondFacts(ts, cond->args[1], true, facts);
        return;
    }
    if (!assumedVal && cond->op == ir::Op::LogOr && cond->args.size() == 2) {
        collectCondFacts(ts, cond->args[0], false, facts);
        collectCondFacts(ts, cond->args[1], false, facts);
        return;
    }
    if (!assumedVal && cond->op == ir::Op::Ite && cond->args.size() == 3) {
        if (auto tb = cond->args[1]->constBool(); tb && *tb) {
            collectCondFacts(ts, cond->args[0], false, facts);
            collectCondFacts(ts, cond->args[2], false, facts);
            return;
        }
        if (auto fb = cond->args[2]->constBool(); fb && *fb) {
            collectCondFacts(ts, cond->args[0], true, facts);
            collectCondFacts(ts, cond->args[1], false, facts);
            return;
        }
    }
    ir::ExprPtr atom = peelWireAlias(ts, cond);
    if (atom && atom->op == ir::Op::LogNot && atom->args.size() == 1 &&
        atom->args[0]->sort == ir::Sort::boolean()) {
        collectCondFacts(ts, atom->args[0], !assumedVal, facts);
        return;
    }
    if (isAtomicGuardExpr(atom))
        facts.push_back(CondFact{std::move(atom), assumedVal});
}

std::optional<bool> lookupFactValue(const ir::TransitionSystem& ts, const ir::ExprPtr& e,
                                    const std::vector<CondFact>& facts) {
    if (!e || e->sort != ir::Sort::boolean())
        return std::nullopt;
    for (const auto& f : facts) {
        if (sameCondViaAliases(ts, e, f.atom))
            return f.value;
    }
    if (e->op == ir::Op::LogNot && e->args.size() == 1) {
        if (auto v = lookupFactValue(ts, e->args[0], facts))
            return !*v;
    }
    return std::nullopt;
}

ir::ExprPtr specializeExpr(const ir::TransitionSystem& ts, const ir::ExprPtr& e,
                           const std::vector<CondFact>& facts,
                           std::unordered_map<const ir::Expr*, ir::ExprPtr>& memo,
                           size_t& budget) {
    if (!e || budget == 0)
        return e;
    if (auto it = memo.find(e.get()); it != memo.end())
        return it->second;
    --budget;

    if (e->sort == ir::Sort::boolean()) {
        if (auto v = lookupFactValue(ts, e, facts)) {
            ir::ExprPtr res = *v ? ir::mkTrue() : ir::mkFalse();
            memo.emplace(e.get(), res);
            return res;
        }
    }

    if (e->op == ir::Op::Ite && e->args.size() == 3) {
        if (auto v = lookupFactValue(ts, e->args[0], facts)) {
            ir::ExprPtr res = specializeExpr(ts, *v ? e->args[1] : e->args[2], facts, memo, budget);
            memo.emplace(e.get(), res);
            return res;
        }
    }

    if (e->args.empty()) {
        memo.emplace(e.get(), e);
        return e;
    }

    bool changed = false;
    std::vector<ir::ExprPtr> newArgs;
    newArgs.reserve(e->args.size());
    for (const auto& a : e->args) {
        ir::ExprPtr na = specializeExpr(ts, a, facts, memo, budget);
        if (na != a)
            changed = true;
        newArgs.push_back(std::move(na));
    }

    if (!changed) {
        memo.emplace(e.get(), e);
        return e;
    }

    ir::ExprPtr rebuilt;
    if (e->op == ir::Op::Ite && newArgs.size() == 3) {
        rebuilt = ir::mkIte(std::move(newArgs[0]), std::move(newArgs[1]), std::move(newArgs[2]));
    } else if (e->op == ir::Op::LogNot && newArgs.size() == 1) {
        rebuilt = ir::mkNot(std::move(newArgs[0]));
    } else if (e->op == ir::Op::LogAnd && newArgs.size() == 2) {
        rebuilt = ir::mkAnd(std::move(newArgs[0]), std::move(newArgs[1]));
    } else if (e->op == ir::Op::LogOr && newArgs.size() == 2) {
        rebuilt = ir::mkOr(std::move(newArgs[0]), std::move(newArgs[1]));
    } else if (newArgs.size() == 2 && newArgs[0]->sort.isReal() && newArgs[1]->sort.isReal() &&
               (e->op == ir::Op::Add || e->op == ir::Op::Sub || e->op == ir::Op::Mul ||
                e->op == ir::Op::Div || e->op == ir::Op::Eq || e->op == ir::Op::Ne ||
                e->op == ir::Op::Lt || e->op == ir::Op::Le || e->op == ir::Op::Gt ||
                e->op == ir::Op::Ge)) {
        rebuilt = mkRealBinOp(ts, e->op, newArgs[0], newArgs[1], e->sort);
    } else {
        auto node = std::make_shared<ir::Expr>();
        node->op = e->op;
        node->sort = e->sort;
        node->args = std::move(newArgs);
        node->payload = e->payload;
        rebuilt = std::move(node);
    }

    memo.emplace(e.get(), rebuilt);
    return rebuilt;
}

/// Converts an operand to the type its expression context imposes on it. IEEE 1800 §11.8.2: the
/// operand takes the context's signedness first, so it is sign-extended only if the *context* is
/// signed (`u16 >= s8` zero-extends `s8`). An assignment or cast (`coerceSort`) instead extends
/// by the operand's own signedness.
ir::ExprPtr propagateSort(const ir::ExprPtr& e, const ir::Sort& target) {
    if (!e->sort.isBV() || !target.isBV() || e->sort.isSigned == target.isSigned)
        return TypeConverter::coerceSort(e, target);
    return TypeConverter::coerceSort(
        TypeConverter::coerceSort(e, ir::Sort::bv(e->sort.width, target.isSigned)), target);
}

/// Sets a flag for the lifetime of the scope and restores the previous value.
class ScopedFlag {
public:
    ScopedFlag(bool& flag, bool value) : flag_(flag), prev_(flag) { flag_ = value; }
    ~ScopedFlag() { flag_ = prev_; }

    ScopedFlag(const ScopedFlag&) = delete;
    ScopedFlag& operator=(const ScopedFlag&) = delete;

private:
    bool& flag_;
    bool prev_;
};

} // namespace

ExprConverter::ExprConverter(ConvertContext& ctx) : AstConverterBase(ctx) {}

void ExprConverter::specializeEnvUnderCond(ConvertContext::Env& env, const ir::ExprPtr& cond,
                                           bool assumedVal) const {
    std::vector<CondFact> facts;
    collectCondFacts(ts(), cond, assumedVal, facts);
    if (facts.empty())
        return;

    std::unordered_map<const ir::Expr*, ir::ExprPtr> memo;
    size_t budget = kMaxSpecializeBudget;
    for (auto& [_, val] : env) {
        if (budget == 0)
            break;
        val = specializeExpr(ts(), val, facts, memo, budget);
    }
}

ir::ExprPtr ExprConverter::convertBinaryOp(ast::BinaryOperator op, const ir::ExprPtr& rawL,
                                           const ir::ExprPtr& rawR, const ir::Sort& resultSort) {
    using BO = ast::BinaryOperator;

    // Logical operators work on 1-bit booleans regardless of operand widths/sorts.
    if (op == BO::LogicalAnd)
        return ir::mkAnd(TypeConverter::toBool(rawL), TypeConverter::toBool(rawR));
    if (op == BO::LogicalOr)
        return ir::mkOr(TypeConverter::toBool(rawL), TypeConverter::toBool(rawR));
    if (op == BO::LogicalImplication)
        return ir::mkImplies(TypeConverter::toBool(rawL), TypeConverter::toBool(rawR));
    if (op == BO::LogicalEquivalence) {
        return ir::mkExpr(ir::Op::Eq, ir::Sort::boolean(),
                          {TypeConverter::toBool(rawL), TypeConverter::toBool(rawR)});
    }

    // Shifts preserve LHS sort. IEEE 1800 §11.4.10: `>>>` sign-fills ONLY when the
    // left operand/result is signed; unsigned `>>>` fills with zeros identically to `>>`.
    if (op == BO::LogicalShiftLeft || op == BO::ArithmeticShiftLeft)
        return ir::mkExpr(ir::Op::Shl, rawL->sort, {rawL, rawR});
    if (op == BO::LogicalShiftRight)
        return ir::mkExpr(ir::Op::LShr, rawL->sort, {rawL, rawR});
    if (op == BO::ArithmeticShiftRight)
        return ir::mkExpr(rawL->sort.isSigned ? ir::Op::AShr : ir::Op::LShr, rawL->sort,
                          {rawL, rawR});

    // Align operand sorts for arithmetic / bitwise / comparisons.
    ir::Sort commonSort = rawL->sort;
    if (rawL->sort.isReal() || rawR->sort.isReal()) {
        commonSort = ir::Sort::real();
    } else {
        uint32_t w = std::max(rawL->sort.width, rawR->sort.width);
        bool isSigned = rawL->sort.isSigned && rawR->sort.isSigned;
        commonSort = ir::Sort::bv(w, isSigned);
    }
    ir::ExprPtr l = propagateSort(rawL, commonSort);
    ir::ExprPtr r = propagateSort(rawR, commonSort);

    if (commonSort.isReal()) {
        switch (op) {
            case BO::Add: return mkRealBinOp(ts(), ir::Op::Add, l, r, commonSort);
            case BO::Subtract: return mkRealBinOp(ts(), ir::Op::Sub, l, r, commonSort);
            case BO::Multiply: return mkRealBinOp(ts(), ir::Op::Mul, l, r, commonSort);
            case BO::Divide: return mkRealBinOp(ts(), ir::Op::Div, l, r, commonSort);
            case BO::Equality:
            case BO::CaseEquality:
                return mkRealBinOp(ts(), ir::Op::Eq, l, r, ir::Sort::boolean());
            case BO::Inequality:
            case BO::CaseInequality:
                return mkRealBinOp(ts(), ir::Op::Ne, l, r, ir::Sort::boolean());
            case BO::LessThan: return mkRealBinOp(ts(), ir::Op::Lt, l, r, ir::Sort::boolean());
            case BO::LessThanEqual: return mkRealBinOp(ts(), ir::Op::Le, l, r, ir::Sort::boolean());
            case BO::GreaterThan: return mkRealBinOp(ts(), ir::Op::Gt, l, r, ir::Sort::boolean());
            case BO::GreaterThanEqual:
                return mkRealBinOp(ts(), ir::Op::Ge, l, r, ir::Sort::boolean());
            default:
                (void)resultSort;
                throw ConvertError("unsupported real binary operator");
        }
    }

    switch (op) {
        case BO::Add: return ir::mkExpr(ir::Op::Add, commonSort, {l, r});
        case BO::Subtract: return ir::mkExpr(ir::Op::Sub, commonSort, {l, r});
        case BO::Multiply: return ir::mkExpr(ir::Op::Mul, commonSort, {l, r});
        case BO::Divide: return ir::mkExpr(ir::Op::Div, commonSort, {l, r});
        case BO::Mod: return ir::mkExpr(ir::Op::Mod, commonSort, {l, r});
        case BO::BinaryAnd: return ir::mkExpr(ir::Op::BitAnd, commonSort, {l, r});
        case BO::BinaryOr: return ir::mkExpr(ir::Op::BitOr, commonSort, {l, r});
        case BO::BinaryXor: return ir::mkExpr(ir::Op::BitXor, commonSort, {l, r});
        case BO::BinaryXnor:
            return ir::mkExpr(ir::Op::BitNot, commonSort,
                              {ir::mkExpr(ir::Op::BitXor, commonSort, {l, r})});
        case BO::Equality:
        case BO::CaseEquality:
            return ir::mkExpr(ir::Op::Eq, ir::Sort::boolean(), {l, r});
        case BO::Inequality:
        case BO::CaseInequality:
            return ir::mkExpr(ir::Op::Ne, ir::Sort::boolean(), {l, r});
        case BO::LessThan: return ir::mkExpr(ir::Op::Lt, ir::Sort::boolean(), {l, r});
        case BO::LessThanEqual: return ir::mkExpr(ir::Op::Le, ir::Sort::boolean(), {l, r});
        case BO::GreaterThan: return ir::mkExpr(ir::Op::Gt, ir::Sort::boolean(), {l, r});
        case BO::GreaterThanEqual: return ir::mkExpr(ir::Op::Ge, ir::Sort::boolean(), {l, r});
        default:
            (void)resultSort;
            throw ConvertError("unsupported binary operator");
    }
}

ir::ExprPtr ExprConverter::convert(const ast::Expression& expr, const ConvertContext::Env& env) {
    try {
        return convertNode(expr, env);
    } catch (const ConvertError& err) {
        ctx_.rethrowWithLocation(err, expr.sourceRange.start());
    }
}

ir::ExprPtr ExprConverter::convertNode(const ast::Expression& expr,
                                       const ConvertContext::Env& env) {
    switch (expr.kind) {
        case ast::ExpressionKind::IntegerLiteral:
            return convertInteger(expr.as<ast::IntegerLiteral>().getValue(), expr);

        case ast::ExpressionKind::UnbasedUnsizedIntegerLiteral:
            return convertInteger(expr.as<ast::UnbasedUnsizedIntegerLiteral>().getValue(), expr);

        case ast::ExpressionKind::RealLiteral:
            return ir::mkReal(
                TypeConverter::doubleToExactRealText(expr.as<ast::RealLiteral>().getValue()));

        case ast::ExpressionKind::NamedValue:
        case ast::ExpressionKind::HierarchicalValue:
            return convertNamedValue(expr.as<ast::ValueExpressionBase>(), expr, env);

        case ast::ExpressionKind::Conversion: {
            const auto& conv = expr.as<ast::ConversionExpression>();
            auto targetSort = TypeConverter::typeToSort(*conv.type);
            if (!targetSort)
                throw ConvertError("unsupported conversion target type");
            ir::ExprPtr operand = convert(conv.operand(), env);
            if (conv.conversionKind == ast::ConversionKind::Propagated)
                return propagateSort(operand, *targetSort);
            return TypeConverter::coerceSort(operand, *targetSort);
        }

        case ast::ExpressionKind::UnaryOp:
            return convertUnaryOp(expr.as<ast::UnaryExpression>(), env);

        case ast::ExpressionKind::BinaryOp: {
            const auto& b = expr.as<ast::BinaryExpression>();
            if (b.op == ast::BinaryOperator::WildcardEquality ||
                b.op == ast::BinaryOperator::WildcardInequality) {
                ir::ExprPtr match =
                    matchItem(convert(b.left(), env), b.right(), WildcardMode::XAndZ, env);
                return b.op == ast::BinaryOperator::WildcardEquality ? match : ir::mkNot(match);
            }
            // `===` / `!==` observe X/Z bits directly, so X must not become an arbitrary value.
            const bool observesX = b.op == ast::BinaryOperator::CaseEquality ||
                                   b.op == ast::BinaryOperator::CaseInequality;
            ScopedFlag rejectScope(rejectUnknowns_, rejectUnknowns_ || observesX);
            auto resSort = TypeConverter::typeToSort(*b.type);
            if (!resSort)
                throw ConvertError("unsupported binary expression result type");
            ir::ExprPtr l = convert(b.left(), env);
            // IEEE 1800 §11.4.7: short-circuit constant LHS for &&, ||, -> so guarded
            // loop expressions like `i > 0 && arr[i - 1] > 0.0` never touch OOB indices.
            if (b.op == ast::BinaryOperator::LogicalAnd) {
                if (auto lv = TypeConverter::tryEvalConstInt(TypeConverter::toBool(l));
                    lv && *lv == 0)
                    return ir::mkFalse();
            } else if (b.op == ast::BinaryOperator::LogicalOr) {
                if (auto lv = TypeConverter::tryEvalConstInt(TypeConverter::toBool(l));
                    lv && *lv != 0)
                    return ir::mkTrue();
            } else if (b.op == ast::BinaryOperator::LogicalImplication) {
                if (auto lv = TypeConverter::tryEvalConstInt(TypeConverter::toBool(l));
                    lv && *lv == 0)
                    return ir::mkTrue();
            }
            // The right operand of a short-circuit operator is evaluated only if it matters.
            ir::ExprPtr path = ctx_.pathCond();
            if (b.op == ast::BinaryOperator::LogicalAnd ||
                b.op == ast::BinaryOperator::LogicalImplication)
                path = ir::mkAnd(path, TypeConverter::toBool(l));
            else if (b.op == ast::BinaryOperator::LogicalOr)
                path = ir::mkAnd(path, ir::mkNot(TypeConverter::toBool(l)));
            ConvertContext::PathScope pathScope(ctx_, std::move(path));
            if (b.op == ast::BinaryOperator::Power)
                return convertPower(b, l, *resSort, env);
            ir::ExprPtr r = convert(b.right(), env);
            return convertBinaryOp(b.op, l, r, *resSort);
        }

        case ast::ExpressionKind::Inside: {
            const auto& in = expr.as<ast::InsideExpression>();
            ir::ExprPtr value = convert(in.left(), env);
            ir::ExprPtr match = ir::mkFalse();
            for (const auto* item : in.rangeList())
                match = ir::mkOr(match, matchItem(value, *item, WildcardMode::XAndZ, env));
            return match;
        }

        case ast::ExpressionKind::ConditionalOp:
            return convertConditionalOp(expr.as<ast::ConditionalExpression>(), env);

        case ast::ExpressionKind::Concatenation:
            return convertConcatenation(expr.as<ast::ConcatenationExpression>(), env);

        case ast::ExpressionKind::Replication:
            return convertReplication(expr.as<ast::ReplicationExpression>(), env);

        case ast::ExpressionKind::ElementSelect:
            return convertElementSelect(expr.as<ast::ElementSelectExpression>(), env);

        case ast::ExpressionKind::RangeSelect:
            return convertRangeSelect(expr.as<ast::RangeSelectExpression>(), env);

        case ast::ExpressionKind::MemberAccess:
            return convertMemberAccess(expr.as<ast::MemberAccessExpression>(), env);

        case ast::ExpressionKind::SimpleAssignmentPattern:
        case ast::ExpressionKind::StructuredAssignmentPattern:
        case ast::ExpressionKind::ReplicatedAssignmentPattern:
            return convertPackedAssignmentPattern(
                static_cast<const ast::AssignmentPatternExpressionBase&>(expr), env);

        case ast::ExpressionKind::LValueReference:
            if (!ctx_.activeLValue())
                throw ConvertError("unexpected LValueReference outside compound assignment");
            return ctx_.activeLValue();

        case ast::ExpressionKind::Call: {
            const auto& call = expr.as<ast::CallExpression>();
            if (call.isSystemCall())
                return convertSystemCall(call, env);
            auto leaves = convertUserFunctionCall(call, env);
            if (leaves.size() != 1 || !leaves[0].first.empty())
                throw ConvertError("non-scalar function call used in scalar context: " +
                                   std::string(call.getSubroutineName()));
            return leaves[0].second;
        }

        default:
            throw ConvertError("unsupported expression kind in FormalRNM subset");
    }
}

ir::ExprPtr ExprConverter::convertInteger(const slang::SVInt& sv, const ast::Expression& expr) {
    if (!sv.hasUnknown() || rejectUnknowns_)
        return TypeConverter::svIntToIr(sv);

    const uint32_t w = static_cast<uint32_t>(sv.getBitWidth());
    const ir::Sort sort = ir::Sort::bv(w, sv.isSigned());
    std::vector<bool> known(w, false);
    std::vector<bool> unknownMask(w, false);
    bool allUnknown = true;
    for (uint32_t i = 0; i < w; ++i) {
        auto bit = sv[static_cast<int32_t>(i)];
        unknownMask[i] = bit.isUnknown();
        known[i] = !bit.isUnknown() && bit.value == 1;
        allUnknown = allUnknown && bit.isUnknown();
    }
    ir::ExprPtr x =
        ts().ref(ctx_.synthesizeUnknown(sort, ctx_.locString(expr.sourceRange.start())));
    if (allUnknown)
        return x;
    x = ir::mkExpr(ir::Op::BitAnd, sort, {x, ir::mkBV(std::move(unknownMask), sort.isSigned)});
    return ir::mkExpr(ir::Op::BitOr, sort, {x, ir::mkBV(std::move(known), sort.isSigned)});
}

ir::ExprPtr ExprConverter::matchItem(const ir::ExprPtr& value, const ast::Expression& item,
                                     WildcardMode mode, const ConvertContext::Env& env) {
    ScopedFlag rejectScope(rejectUnknowns_, true);

    if (item.kind == ast::ExpressionKind::ValueRange) {
        const auto& range = item.as<ast::ValueRangeExpression>();
        if (range.rangeKind != ast::ValueRangeKind::Simple)
            throw ConvertError("tolerance ranges (+/-, +%-) in 'inside' are not supported");
        auto isUnbounded = [](const ast::Expression& bound) {
            const ast::Expression* e = &bound;
            while (e->kind == ast::ExpressionKind::Conversion)
                e = &e->as<ast::ConversionExpression>().operand();
            return e->kind == ast::ExpressionKind::UnboundedLiteral;
        };
        ir::ExprPtr res = ir::mkTrue();
        // `$` denotes the lowest / highest value of the operand type: no constraint.
        if (!isUnbounded(range.left())) {
            res = ir::mkAnd(res, convertBinaryOp(ast::BinaryOperator::GreaterThanEqual, value,
                                                 convert(range.left(), env), ir::Sort::boolean()));
        }
        if (!isUnbounded(range.right())) {
            res = ir::mkAnd(res, convertBinaryOp(ast::BinaryOperator::LessThanEqual, value,
                                                 convert(range.right(), env), ir::Sort::boolean()));
        }
        return res;
    }

    if (mode != WildcardMode::None && value->sort.isBV() && item.type->isIntegral()) {
        ast::EvalContext evalCtx(ctx_.topInstance());
        auto cv = item.eval(evalCtx);
        if (cv && cv.isInteger() && cv.integer().hasUnknown()) {
            const auto& sv = cv.integer();
            const uint32_t itemW = static_cast<uint32_t>(sv.getBitWidth());
            const uint32_t w = std::max(itemW, value->sort.width);
            const bool isSigned = value->sort.isSigned && sv.isSigned();
            std::vector<bool> care(w, true);
            std::vector<bool> want(w, false);
            for (uint32_t i = 0; i < w; ++i) {
                if (i >= itemW && !isSigned)
                    continue; // zero-extended item bits
                auto bit = sv[static_cast<int32_t>(std::min(i, itemW - 1))];
                if (bit.isUnknown()) {
                    // SVInt encodes X and Z as distinct sentinel values.
                    const bool isZ = bit.value == slang::logic_t::Z_VALUE;
                    if (mode == WildcardMode::ZOnly && !isZ)
                        return ir::mkFalse(); // a 2-state value never equals an X bit
                    care[i] = false;
                } else {
                    want[i] = bit.value == 1;
                }
            }
            const ir::Sort s = ir::Sort::bv(w, isSigned);
            ir::ExprPtr masked =
                ir::mkExpr(ir::Op::BitAnd, s,
                           {TypeConverter::coerceSort(value, s), ir::mkBV(std::move(care), isSigned)});
            return ir::mkExpr(ir::Op::Eq, ir::Sort::boolean(),
                              {masked, ir::mkBV(std::move(want), isSigned)});
        }
    }
    return convertBinaryOp(ast::BinaryOperator::Equality, value, convert(item, env),
                           ir::Sort::boolean());
}

std::optional<int64_t> ExprConverter::evalConstInt(const ast::Expression& expr,
                                                   const ConvertContext::Env& env) {
    if (auto c = ctx_.evalConstInt(expr))
        return c;
    return TypeConverter::tryEvalConstInt(convert(expr, env));
}

std::pair<uint32_t, uint32_t> ExprConverter::evalRangeBounds(const ast::RangeSelectExpression& sel,
                                                             const ConvertContext::Env& env) {
    auto lOpt = evalConstInt(sel.left(), env);
    auto rOpt = evalConstInt(sel.right(), env);
    if (!lOpt || !rOpt)
        throw ConvertError("non-constant range-select bounds are not supported");
    return ctx_.evalRangeBoundsFromInts(sel, *lOpt, *rOpt);
}

std::optional<ExprConverter::ResolvedPath> ExprConverter::tryResolvePath(
    const ast::Expression& expr, const ConvertContext::Env& env) {
    switch (expr.kind) {
        case ast::ExpressionKind::NamedValue:
        case ast::ExpressionKind::HierarchicalValue: {
            const auto& nv = expr.as<ast::ValueExpressionBase>();
            if (nv.symbol.kind == ast::SymbolKind::Parameter ||
                nv.symbol.kind == ast::SymbolKind::EnumValue ||
                nv.symbol.kind == ast::SymbolKind::Genvar) {
                return std::nullopt;
            }
            return ResolvedPath{.root = &nv.symbol};
        }
        case ast::ExpressionKind::MemberAccess: {
            const auto& mem = expr.as<ast::MemberAccessExpression>();
            auto base = tryResolvePath(mem.value(), env);
            if (!base)
                return std::nullopt;
            const auto& baseCanon = mem.value().type->getCanonicalType();
            if (baseCanon.kind == ast::SymbolKind::UnpackedStructType) {
                base->unpackedPath.pushField(std::string(mem.member.name));
                return base;
            }
            if (baseCanon.kind == ast::SymbolKind::PackedStructType) {
                const auto& field = mem.member.as<ast::FieldSymbol>();
                uint32_t fieldLo = static_cast<uint32_t>(field.bitOffset);
                uint32_t fieldW = static_cast<uint32_t>(field.getType().getBitWidth());
                uint32_t baseLo = base->hasSlice ? base->lo : 0;
                base->hasSlice = true;
                base->lo = baseLo + fieldLo;
                base->hi = base->lo + fieldW - 1;
                return base;
            }
            return std::nullopt;
        }
        case ast::ExpressionKind::ElementSelect: {
            const auto& sel = expr.as<ast::ElementSelectExpression>();
            auto base = tryResolvePath(sel.value(), env);
            if (!base)
                return std::nullopt;
            auto idx = evalConstInt(sel.selector(), env);
            if (!idx)
                return std::nullopt;
            const auto& baseCanon = sel.value().type->getCanonicalType();
            if (baseCanon.kind == ast::SymbolKind::FixedSizeUnpackedArrayType) {
                const auto& arrTy = baseCanon.as<ast::FixedSizeUnpackedArrayType>();
                if (!arrTy.range.containsPoint(static_cast<int32_t>(*idx)))
                    throw ConvertError("unpacked array index out of bounds");
                base->unpackedPath.pushIndex(static_cast<int32_t>(*idx));
                return base;
            }
            if (baseCanon.kind == ast::SymbolKind::DynamicArrayType) {
                auto sz = ctx_.findDynamicArraySize(base->root);
                if (!sz)
                    throw ConvertError("dynamic array has unknown size in FormalRNM subset");
                if (*idx < 0 || static_cast<uint64_t>(*idx) >= *sz)
                    throw ConvertError("dynamic array index out of bounds");
                base->unpackedPath.pushIndex(static_cast<int32_t>(*idx));
                return base;
            }
            const auto range = sel.value().type->getFixedRange();
            if (!range.containsPoint(static_cast<int32_t>(*idx)))
                throw ConvertError("packed element-select index out of bounds");
            uint32_t elemW = static_cast<uint32_t>(sel.type->getBitWidth());
            uint32_t translated = static_cast<uint32_t>(
                range.translateIndex(static_cast<int32_t>(*idx)));
            uint32_t baseLo = base->hasSlice ? base->lo : 0;
            base->hasSlice = true;
            base->lo = baseLo + translated * elemW;
            base->hi = base->lo + elemW - 1;
            return base;
        }
        case ast::ExpressionKind::RangeSelect: {
            const auto& sel = expr.as<ast::RangeSelectExpression>();
            auto base = tryResolvePath(sel.value(), env);
            if (!base)
                return std::nullopt;
            if (!evalConstInt(sel.left(), env))
                return std::nullopt;
            auto [hiIdx, loIdx] = evalRangeBounds(sel, env);
            uint32_t elemW = packedElementWidth(*sel.value().type);
            uint32_t baseLo = base->hasSlice ? base->lo : 0;
            base->hasSlice = true;
            base->lo = baseLo + loIdx * elemW;
            base->hi = baseLo + (hiIdx + 1) * elemW - 1;
            return base;
        }
        default:
            return std::nullopt;
    }
}

ExprConverter::ResolvedPath ExprConverter::resolvePath(const ast::Expression& expr,
                                                       const ConvertContext::Env& env) {
    if (auto rp = tryResolvePath(expr, env))
        return *rp;
    const std::string loc = ctx_.locString(expr.sourceRange.start());
    throw ConvertError("unsupported assignment target" + (loc.empty() ? "" : " at " + loc) +
                       ": expected a variable, member, constant select, or concatenation of these");
}

std::vector<ExprConverter::TargetPart> ExprConverter::splitTarget(const ast::Expression& lhs,
                                                                  const ir::ExprPtr& rhs,
                                                                  const ConvertContext::Env& env) {
    if (lhs.kind != ast::ExpressionKind::Concatenation)
        return {{&lhs, resolvePath(lhs, env), rhs}};

    std::vector<const ast::Expression*> flat; // most significant first
    auto flatten = [&](auto& self, const ast::Expression& e) -> void {
        if (e.kind == ast::ExpressionKind::Concatenation) {
            for (const auto* op : e.as<ast::ConcatenationExpression>().operands())
                self(self, *op);
        } else {
            flat.push_back(&e);
        }
    };
    flatten(flatten, lhs);

    uint32_t lo = static_cast<uint32_t>(lhs.type->getBitWidth());
    const ir::ExprPtr value = TypeConverter::coerceSort(rhs, ir::Sort::bv(lo));
    std::vector<TargetPart> parts;
    parts.reserve(flat.size());
    for (const auto* e : flat) {
        const uint32_t width = static_cast<uint32_t>(e->type->getBitWidth());
        lo -= width;
        TargetPart part{e, resolvePath(*e, env), ir::mkExtract(value, lo + width - 1, lo)};
        for (const auto& other : parts) {
            const auto& p = part.path;
            const auto& q = other.path;
            if (p.root == q.root && p.unpackedPath == q.unpackedPath &&
                (!p.hasSlice || !q.hasSlice || (p.lo <= q.hi && q.lo <= p.hi))) {
                const std::string loc = ctx_.locString(lhs.sourceRange.start());
                throw ConvertError("concatenation target" + (loc.empty() ? "" : " at " + loc) +
                                   " assigns '" + std::string(p.root->name) +
                                   p.unpackedPath.str() +
                                   "' more than once; the result depends on evaluation order");
            }
        }
        parts.push_back(std::move(part));
    }
    return parts;
}

ExprConverter::LeafValueList ExprConverter::convertAggregate(const ast::Expression& expr,
                                                             const ConvertContext::Env& env) {
    auto leaves = TypeConverter::flattenLeaves(*expr.type);
    if (leaves.empty())
        throw ConvertError("unsupported aggregate expression type");

    // Scalar (includes packed structs and packed arrays).
    if (leaves.size() == 1 && leaves[0].suffix.empty())
        return {{AggregatePath{}, TypeConverter::coerceSort(convert(expr, env), leaves[0].sort)}};

    const auto& canon = expr.type->getCanonicalType();

    switch (expr.kind) {
        case ast::ExpressionKind::Conversion:
            return convertAggregate(expr.as<ast::ConversionExpression>().operand(), env);

        case ast::ExpressionKind::ConditionalOp: {
            const auto& c = expr.as<ast::ConditionalExpression>();
            ir::ExprPtr cond = ir::mkTrue();
            for (const auto& item : c.conditions)
                cond = ir::mkAnd(cond, TypeConverter::toBool(convert(*item.expr, env)));
            if (auto cv = TypeConverter::tryEvalConstInt(cond))
                return convertAggregate(*cv != 0 ? c.left() : c.right(), env);
            auto branch = [&](const ast::Expression& e, const ir::ExprPtr& taken) {
                ConvertContext::PathScope pathScope(ctx_, ir::mkAnd(ctx_.pathCond(), taken));
                return convertAggregate(e, env);
            };
            auto tVals = branch(c.left(), cond);
            auto fVals = branch(c.right(), ir::mkNot(cond));
            if (tVals.size() != fVals.size() || tVals.size() != leaves.size())
                throw ConvertError("mismatched aggregate branch shapes in conditional expression");
            LeafValueList out;
            out.reserve(leaves.size());
            for (size_t i = 0; i < leaves.size(); ++i) {
                ir::ExprPtr t = TypeConverter::coerceSort(tVals[i].second, leaves[i].sort);
                ir::ExprPtr f = TypeConverter::coerceSort(fVals[i].second, leaves[i].sort);
                out.emplace_back(leaves[i].suffix, ir::mkIte(cond, t, f));
            }
            return out;
        }

        case ast::ExpressionKind::SimpleAssignmentPattern:
        case ast::ExpressionKind::StructuredAssignmentPattern:
        case ast::ExpressionKind::ReplicatedAssignmentPattern: {
            const auto& pat = static_cast<const ast::AssignmentPatternExpressionBase&>(expr);
            auto elems = pat.elements();
            LeafValueList out;
            if (canon.kind == ast::SymbolKind::UnpackedStructType) {
                const auto& st = canon.as<ast::UnpackedStructType>();
                if (elems.size() != st.fields.size())
                    throw ConvertError("assignment pattern field count mismatch");
                for (size_t i = 0; i < st.fields.size(); ++i) {
                    const auto* field = st.fields[i];
                    auto subVals = convertAggregate(*elems[i], env);
                    AggregatePath prefix;
                    prefix.pushField(std::string(field->name));
                    for (auto& [suf, val] : subVals)
                        out.emplace_back(prefix.concat(suf), std::move(val));
                }
                return out;
            }
            if (canon.kind == ast::SymbolKind::FixedSizeUnpackedArrayType) {
                const auto& arr = canon.as<ast::FixedSizeUnpackedArrayType>();
                const auto range = arr.range;
                if (elems.size() != range.width())
                    throw ConvertError("assignment pattern array element count mismatch");
                const int32_t step = range.isDescending() ? -1 : 1;
                int32_t idx = range.left;
                for (size_t i = 0; i < elems.size(); ++i, idx += step) {
                    auto subVals = convertAggregate(*elems[i], env);
                    AggregatePath prefix;
                    prefix.pushIndex(idx);
                    for (auto& [suf, val] : subVals)
                        out.emplace_back(prefix.concat(suf), std::move(val));
                }
                return out;
            }
            throw ConvertError("unsupported aggregate assignment pattern type");
        }

        case ast::ExpressionKind::Call: {
            const auto& call = expr.as<ast::CallExpression>();
            if (call.isSystemCall())
                throw ConvertError("system call cannot produce aggregate value");
            return convertUserFunctionCall(call, env);
        }

        case ast::ExpressionKind::NamedValue:
        case ast::ExpressionKind::HierarchicalValue:
        case ast::ExpressionKind::MemberAccess:
        case ast::ExpressionKind::ElementSelect: {
            if (expr.kind == ast::ExpressionKind::NamedValue ||
                expr.kind == ast::ExpressionKind::HierarchicalValue) {
                const auto& nv = expr.as<ast::ValueExpressionBase>();
                if (nv.symbol.kind == ast::SymbolKind::Parameter) {
                    return TypeConverter::flattenConstant(
                        *expr.type, nv.symbol.as<ast::ParameterSymbol>().getValue());
                }
            }
            if (auto rp = tryResolvePath(expr, env)) {
                LeafValueList out;
                out.reserve(leaves.size());
                for (const auto& leaf : leaves) {
                    out.emplace_back(
                        leaf.suffix,
                        ctx_.readSymbol(*rp->root, env, rp->unpackedPath.concat(leaf.suffix)));
                }
                return out;
            }
            if (expr.kind == ast::ExpressionKind::MemberAccess) {
                const auto& mem = expr.as<ast::MemberAccessExpression>();
                auto baseVals = convertAggregate(mem.value(), env);
                PathStep want = PathStep::makeField(std::string(mem.member.name));
                LeafValueList out;
                for (auto& [suf, val] : baseVals) {
                    if (!suf.steps.empty() && suf.steps.front() == want)
                        out.emplace_back(suf.tail(), std::move(val));
                }
                if (out.empty())
                    throw ConvertError("failed to resolve aggregate member: ." +
                                       std::string(mem.member.name));
                return out;
            }
            if (expr.kind == ast::ExpressionKind::ElementSelect) {
                const auto& sel = expr.as<ast::ElementSelectExpression>();
                auto idx = evalConstInt(sel.selector(), env);
                if (!idx)
                    return convertDynamicElement(sel, env);
                const auto& selBaseCanon = sel.value().type->getCanonicalType();
                if (selBaseCanon.kind == ast::SymbolKind::FixedSizeUnpackedArrayType) {
                    const auto& arrTy = selBaseCanon.as<ast::FixedSizeUnpackedArrayType>();
                    if (!arrTy.range.containsPoint(static_cast<int32_t>(*idx)))
                        throw ConvertError("unpacked array index out of bounds");
                }
                auto baseVals = convertAggregate(sel.value(), env);
                PathStep want = PathStep::makeIndex(static_cast<int32_t>(*idx));
                LeafValueList out;
                for (auto& [suf, val] : baseVals) {
                    if (!suf.steps.empty() && suf.steps.front() == want)
                        out.emplace_back(suf.tail(), std::move(val));
                }
                if (out.empty())
                    throw ConvertError("failed to resolve aggregate array element: [" +
                                       std::to_string(*idx) + "]");
                return out;
            }
            throw ConvertError("unsupported aggregate path expression");
        }

        default:
            throw ConvertError("unsupported aggregate expression kind");
    }
}

ir::ExprPtr ExprConverter::convertNamedValue(const ast::ValueExpressionBase& nv,
                                             const ast::Expression& expr,
                                             const ConvertContext::Env& env) {
    if (nv.symbol.kind == ast::SymbolKind::Parameter) {
        const auto& cv = nv.symbol.as<ast::ParameterSymbol>().getValue();
        if (cv.isInteger())
            return convertInteger(cv.integer(), expr);
        return TypeConverter::constantToIr(cv);
    }
    if (nv.symbol.kind == ast::SymbolKind::EnumValue)
        return TypeConverter::constantToIr(nv.symbol.as<ast::EnumValueSymbol>().getValue());
    if (nv.symbol.kind == ast::SymbolKind::Genvar) {
        ast::EvalContext evalCtx(ctx_.topInstance());
        return TypeConverter::constantToIr(expr.eval(evalCtx));
    }
    return ctx_.readSymbol(nv.symbol, env);
}

ir::ExprPtr ExprConverter::convertUnaryOp(const ast::UnaryExpression& u,
                                          const ConvertContext::Env& env) {
    ir::ExprPtr a = convert(u.operand(), env);
    using UO = ast::UnaryOperator;
    switch (u.op) {
        case UO::Plus: return a;
        case UO::Minus: return ir::mkExpr(ir::Op::Neg, a->sort, {a});
        case UO::BitwiseNot: return ir::mkExpr(ir::Op::BitNot, a->sort, {a});
        case UO::LogicalNot: return ir::mkNot(TypeConverter::toBool(a));
        case UO::BitwiseAnd: return ir::mkExpr(ir::Op::RedAnd, ir::Sort::boolean(), {a});
        case UO::BitwiseOr: return ir::mkExpr(ir::Op::RedOr, ir::Sort::boolean(), {a});
        case UO::BitwiseXor: return ir::mkExpr(ir::Op::RedXor, ir::Sort::boolean(), {a});
        case UO::BitwiseNand:
            return ir::mkNot(ir::mkExpr(ir::Op::RedAnd, ir::Sort::boolean(), {a}));
        case UO::BitwiseNor:
            return ir::mkNot(ir::mkExpr(ir::Op::RedOr, ir::Sort::boolean(), {a}));
        case UO::BitwiseXnor:
            return ir::mkNot(ir::mkExpr(ir::Op::RedXor, ir::Sort::boolean(), {a}));
        default:
            throw ConvertError("unsupported unary operator");
    }
}

ir::ExprPtr ExprConverter::convertConditionalOp(const ast::ConditionalExpression& c,
                                                const ConvertContext::Env& env) {
    auto resSort = TypeConverter::typeToSort(*c.type);
    if (!resSort)
        throw ConvertError("unsupported conditional expression result type");
    ir::ExprPtr cond = ir::mkTrue();
    for (const auto& item : c.conditions)
        cond = ir::mkAnd(cond, TypeConverter::toBool(convert(*item.expr, env)));
    if (auto cv = TypeConverter::tryEvalConstInt(cond))
        return TypeConverter::coerceSort(convert(*cv != 0 ? c.left() : c.right(), env), *resSort);
    auto branch = [&](const ast::Expression& e, const ir::ExprPtr& taken) {
        ConvertContext::PathScope pathScope(ctx_, ir::mkAnd(ctx_.pathCond(), taken));
        return TypeConverter::coerceSort(convert(e, env), *resSort);
    };
    ir::ExprPtr tVal = branch(c.left(), cond);
    ir::ExprPtr fVal = branch(c.right(), ir::mkNot(cond));
    return ir::mkIte(cond, tVal, fVal);
}

ir::ExprPtr ExprConverter::convertConcatenation(const ast::ConcatenationExpression& cat,
                                                const ConvertContext::Env& env) {
    std::vector<ir::ExprPtr> parts;
    uint32_t totalW = 0;
    for (const auto* op : cat.operands()) {
        ir::ExprPtr p = convert(*op, env);
        if (!p->sort.isBV())
            throw ConvertError("non-bitvector operand in concatenation");
        totalW += p->sort.width;
        parts.push_back(std::move(p));
    }
    return ir::mkExpr(ir::Op::Concat, ir::Sort::bv(totalW, false), std::move(parts));
}

ir::ExprPtr ExprConverter::convertReplication(const ast::ReplicationExpression& rep,
                                              const ConvertContext::Env& env) {
    auto cnt = evalConstInt(rep.count(), env);
    if (!cnt || *cnt <= 0)
        throw ConvertError("replication count must be a positive constant");
    ir::ExprPtr inner = convert(rep.concat(), env);
    if (!inner->sort.isBV())
        throw ConvertError("non-bitvector operand in replication");
    std::vector<ir::ExprPtr> parts(static_cast<size_t>(*cnt), inner);
    uint32_t totalW = inner->sort.width * static_cast<uint32_t>(*cnt);
    return ir::mkExpr(ir::Op::Concat, ir::Sort::bv(totalW, false), std::move(parts));
}

ir::ExprPtr ExprConverter::convertElementSelect(const ast::ElementSelectExpression& sel,
                                                const ConvertContext::Env& env) {
    auto idx = evalConstInt(sel.selector(), env);
    if (!idx) {
        auto vals = convertDynamicElement(sel, env);
        if (vals.size() != 1 || !vals[0].first.empty())
            throw ConvertError("array element used as a scalar is an aggregate");
        return vals[0].second;
    }

    const auto& baseCanon = sel.value().type->getCanonicalType();
    if (baseCanon.kind == ast::SymbolKind::FixedSizeUnpackedArrayType) {
        const auto& arrTy = baseCanon.as<ast::FixedSizeUnpackedArrayType>();
        if (!arrTy.range.containsPoint(static_cast<int32_t>(*idx)))
            throw ConvertError("unpacked array index out of bounds");
        if (auto rp = tryResolvePath(sel, env))
            return ctx_.readSymbol(*rp->root, env, rp->unpackedPath);
        auto baseVals = convertAggregate(sel.value(), env);
        AggregatePath targetKey;
        targetKey.pushIndex(static_cast<int32_t>(*idx));
        for (const auto& [suf, val] : baseVals) {
            if (suf == targetKey)
                return val;
        }
        throw ConvertError("failed to resolve unpacked array element: " + targetKey.str());
    }
    if (baseCanon.kind == ast::SymbolKind::DynamicArrayType) {
        if (auto rp = tryResolvePath(sel, env))
            return ctx_.readSymbol(*rp->root, env, rp->unpackedPath);
        throw ConvertError("unsupported dynamic array element select expression");
    }

    ir::ExprPtr val = convert(sel.value(), env);
    const auto range = sel.value().type->getFixedRange();
    if (!range.containsPoint(static_cast<int32_t>(*idx)))
        throw ConvertError("packed element-select index out of bounds");
    uint32_t elemW = static_cast<uint32_t>(sel.type->getBitWidth());
    uint32_t translated = static_cast<uint32_t>(range.translateIndex(static_cast<int32_t>(*idx)));
    uint32_t lo = translated * elemW;
    uint32_t hi = lo + elemW - 1;
    ir::ExprPtr extracted = ir::mkExtract(val, hi, lo);
    if (auto sort = TypeConverter::typeToSort(*sel.type))
        return TypeConverter::coerceSort(extracted, *sort);
    return extracted;
}

uint32_t ExprConverter::packedElementWidth(const ast::Type& type) {
    const auto& canon = type.getCanonicalType();
    if (canon.kind == ast::SymbolKind::PackedArrayType)
        return static_cast<uint32_t>(canon.as<ast::PackedArrayType>().elementType.getBitWidth());
    return 1;
}

ExprConverter::IndexChoices ExprConverter::indexChoices(const ir::ExprPtr& index, int64_t first,
                                                        int64_t last) const {
    if (!index->sort.isBV())
        throw ConvertError("array index must be integral");
    const uint32_t w = index->sort.width;
    const bool isSigned = index->sort.isSigned;
    const int64_t kMax = std::numeric_limits<int64_t>::max();
    const int64_t maxVal = w >= 63 ? kMax : (int64_t{1} << (isSigned ? w - 1 : w)) - 1;
    const int64_t minVal = !isSigned ? 0 : w > 63 ? -kMax : -(int64_t{1} << (w - 1));

    IndexChoices out;
    out.exhaustive = first <= minVal && maxVal <= last;
    const int64_t lo = std::max(first, minVal);
    const int64_t hi = std::min(last, maxVal);
    if (hi >= lo && hi - lo >= kMaxDynamicChoices) {
        throw ConvertError("an index that is not constant may select at most " +
                           std::to_string(kMaxDynamicChoices) + " elements");
    }
    for (int64_t v = lo; v <= hi; ++v) {
        ir::ExprPtr c;
        if (w > 64) {
            // `mkBV` takes 64 bits: spell out the sign extension of a negative index.
            std::vector<bool> bits(w, v < 0);
            for (uint32_t b = 0; b < 64; ++b)
                bits[b] = ((static_cast<uint64_t>(v) >> b) & 1) != 0;
            c = ir::mkBV(std::move(bits), isSigned);
        } else {
            c = ir::mkBV(static_cast<uint64_t>(v), w, isSigned);
        }
        out.values.emplace_back(ir::mkExpr(ir::Op::Eq, ir::Sort::boolean(), {index, c}),
                                static_cast<int32_t>(v));
    }
    return out;
}

ir::ExprPtr ExprConverter::outOfRangeRead(const ir::Sort& sort, const ast::Expression& expr) {
    const std::string loc = ctx_.locString(expr.sourceRange.start());
    return ctx_.prunableUnknown("out_of_range", sort, loc,
                                "index" + (loc.empty() ? "" : " at " + loc) +
                                    " can be out of range; the value read is then arbitrary");
}

ExprConverter::LeafValueList ExprConverter::convertDynamicElement(
    const ast::ElementSelectExpression& sel, const ConvertContext::Env& env) {
    const auto& baseTy = *sel.value().type;
    const auto& baseCanon = baseTy.getCanonicalType();
    const bool unpacked = baseCanon.kind == ast::SymbolKind::FixedSizeUnpackedArrayType;
    if (!unpacked && !baseCanon.isIntegral())
        throw ConvertError("an index that is not constant is supported only for packed and "
                           "fixed-size unpacked arrays");

    const ir::ExprPtr index = convert(sel.selector(), env);
    const auto range = unpacked ? baseCanon.as<ast::FixedSizeUnpackedArrayType>().range
                                : baseTy.getFixedRange();
    const auto choices = indexChoices(index, range.lower(), range.upper());

    const auto leaves = TypeConverter::flattenLeaves(*sel.type);
    // Leaf values of each element, in the order of `choices.values`.
    std::vector<std::vector<ir::ExprPtr>> elems;
    elems.reserve(choices.values.size());
    if (unpacked) {
        std::unordered_map<int32_t, std::vector<ir::ExprPtr>> byIndex;
        for (auto& [suffix, val] : convertAggregate(sel.value(), env))
            byIndex[suffix.steps.front().index].push_back(std::move(val));
        for (const auto& [_, i] : choices.values)
            elems.push_back(byIndex.at(i));
    } else {
        const ir::ExprPtr base = convert(sel.value(), env);
        const uint32_t w = static_cast<uint32_t>(sel.type->getBitWidth());
        for (const auto& [_, i] : choices.values) {
            const uint32_t lo = static_cast<uint32_t>(range.translateIndex(i)) * w;
            elems.push_back({ir::mkExtract(base, lo + w - 1, lo)});
        }
    }

    LeafValueList out;
    out.reserve(leaves.size());
    for (size_t k = 0; k < leaves.size(); ++k) {
        ir::ExprPtr acc = choices.exhaustive ? nullptr : outOfRangeRead(leaves[k].sort, sel);
        for (size_t i = choices.values.size(); i-- > 0;) {
            ir::ExprPtr v = TypeConverter::coerceSort(elems[i].at(k), leaves[k].sort);
            acc = acc ? ir::mkIte(choices.values[i].first, v, acc) : v;
        }
        out.emplace_back(leaves[k].suffix, std::move(acc));
    }
    return out;
}

ExprConverter::SliceChoices ExprConverter::sliceChoices(const ast::RangeSelectExpression& sel,
                                                        const ConvertContext::Env& env) {
    const auto count = evalConstInt(sel.right(), env);
    if (sel.getSelectionKind() == ast::RangeSelectionKind::Simple || !count || *count <= 0 ||
        !sel.value().type->isIntegral())
        throw ConvertError("non-constant range-select bounds are not supported");

    const auto range = sel.value().type->getFixedRange();
    const int64_t size = range.width();
    const int64_t elemW = packedElementWidth(*sel.value().type);
    const bool up = sel.getSelectionKind() == ast::RangeSelectionKind::IndexedUp;
    // Every base index for which at least one selected element exists.
    const int64_t first = up ? range.lower() - (*count - 1) : range.lower();
    const int64_t last = up ? range.upper() : range.upper() + (*count - 1);
    const auto choices = indexChoices(convert(sel.left(), env), first, last);

    SliceChoices out;
    out.exhaustive = choices.exhaustive;
    for (const auto& [cond, base] : choices.values) {
        const int64_t a = range.translateIndex(base);
        const int64_t b = range.translateIndex(
            static_cast<int32_t>(up ? base + (*count - 1) : base - (*count - 1)));
        const int64_t lo = std::min(a, b);
        const int64_t hi = std::max(a, b);
        const int64_t clippedLo = std::max<int64_t>(lo, 0);
        const int64_t clippedHi = std::min(hi, size - 1);
        out.slices.push_back({cond, static_cast<uint32_t>((clippedHi + 1) * elemW - 1),
                              static_cast<uint32_t>(clippedLo * elemW),
                              static_cast<uint32_t>((clippedLo - lo) * elemW)});
    }
    return out;
}

std::vector<ExprConverter::DynamicTarget> ExprConverter::dynamicTargets(
    const ast::Expression& expr, const ConvertContext::Env& env) {
    if (auto rp = tryResolvePath(expr, env))
        return {{ir::mkTrue(), *rp, 0}};

    std::vector<DynamicTarget> out;
    auto add = [&](DynamicTarget target) {
        if (out.size() >= static_cast<size_t>(kMaxDynamicChoices))
            throw ConvertError("assignment target selects among too many elements");
        out.push_back(std::move(target));
    };
    // Narrows a target to bits [lo +: width] of its current slice.
    auto narrow = [](DynamicTarget t, uint32_t lo, uint32_t width) {
        const uint32_t baseLo = t.path.hasSlice ? t.path.lo : 0;
        t.path.hasSlice = true;
        t.path.lo = baseLo + lo;
        t.path.hi = t.path.lo + width - 1;
        return t;
    };

    switch (expr.kind) {
        case ast::ExpressionKind::MemberAccess: {
            const auto& mem = expr.as<ast::MemberAccessExpression>();
            const bool packed =
                mem.value().type->getCanonicalType().kind == ast::SymbolKind::PackedStructType;
            for (auto& base : dynamicTargets(mem.value(), env)) {
                if (packed) {
                    const auto& field = mem.member.as<ast::FieldSymbol>();
                    add(narrow(base, static_cast<uint32_t>(field.bitOffset),
                               static_cast<uint32_t>(field.getType().getBitWidth())));
                } else {
                    base.path.unpackedPath.pushField(std::string(mem.member.name));
                    add(std::move(base));
                }
            }
            return out;
        }
        case ast::ExpressionKind::ElementSelect: {
            const auto& sel = expr.as<ast::ElementSelectExpression>();
            const auto& baseCanon = sel.value().type->getCanonicalType();
            const bool unpacked = baseCanon.kind == ast::SymbolKind::FixedSizeUnpackedArrayType;
            if (!unpacked && !baseCanon.isIntegral())
                break;
            const auto range = unpacked ? baseCanon.as<ast::FixedSizeUnpackedArrayType>().range
                                        : sel.value().type->getFixedRange();
            const uint32_t w = unpacked ? 0 : static_cast<uint32_t>(sel.type->getBitWidth());
            const auto choices =
                indexChoices(convert(sel.selector(), env), range.lower(), range.upper());
            for (const auto& base : dynamicTargets(sel.value(), env)) {
                for (const auto& [cond, i] : choices.values) {
                    DynamicTarget t = base;
                    if (unpacked)
                        t.path.unpackedPath.pushIndex(i);
                    else
                        t = narrow(t, static_cast<uint32_t>(range.translateIndex(i)) * w, w);
                    t.cond = ir::mkAnd(base.cond, cond);
                    add(std::move(t));
                }
            }
            return out;
        }
        case ast::ExpressionKind::RangeSelect: {
            const auto& sel = expr.as<ast::RangeSelectExpression>();
            const auto bases = dynamicTargets(sel.value(), env);
            SliceChoices choices;
            if (evalConstInt(sel.left(), env)) {
                const auto [hi, lo] = evalRangeBounds(sel, env);
                const uint32_t w = packedElementWidth(*sel.value().type);
                choices.slices.push_back({ir::mkTrue(), (hi + 1) * w - 1, lo * w, 0});
            } else {
                choices = sliceChoices(sel, env);
            }
            for (const auto& base : bases) {
                for (const auto& c : choices.slices) {
                    DynamicTarget t = narrow(base, c.lo, c.hi - c.lo + 1);
                    t.cond = ir::mkAnd(base.cond, c.cond);
                    t.skip = c.skip;
                    add(std::move(t));
                }
            }
            return out;
        }
        default: break;
    }
    resolvePath(expr, env); // reports why this is not a supported target
    return out;
}

ir::ExprPtr ExprConverter::convertPower(const ast::BinaryExpression& b, const ir::ExprPtr& base,
                                        const ir::Sort& resultSort,
                                        const ConvertContext::Env& env) {
    constexpr int64_t kMaxExponent = 64;
    ast::EvalContext evalCtx(ctx_.topInstance());
    if (auto cv = b.eval(evalCtx); cv.isReal() || (cv.isInteger() && !cv.hasUnknown()))
        return TypeConverter::coerceSort(TypeConverter::constantToIr(cv), resultSort);

    std::optional<int64_t> n;
    if (auto e = b.right().eval(evalCtx); e.isReal()) {
        const double d = e.real();
        if (d == std::floor(d) && std::abs(d) <= static_cast<double>(kMaxExponent))
            n = static_cast<int64_t>(d);
    } else if (e.isInteger()) {
        n = e.integer().as<int64_t>();
    } else if (b.right().type->isIntegral()) {
        n = evalConstInt(b.right(), env); // e.g. the variable of an unrolled loop
    }
    if (!n || *n < 0 || *n > kMaxExponent)
        throw ConvertError("'**' requires a constant integer exponent between 0 and " +
                           std::to_string(kMaxExponent));
    const ir::ExprPtr x = TypeConverter::coerceSort(base, resultSort);
    ir::ExprPtr acc = resultSort.isReal()
                          ? ir::mkReal("1.0")
                          : ir::mkBV(1, resultSort.width, resultSort.isSigned);
    for (int64_t i = 0; i < *n; ++i)
        acc = i == 0 ? x : convertBinaryOp(ast::BinaryOperator::Multiply, acc, x, resultSort);
    return acc;
}

ir::ExprPtr ExprConverter::convertRangeSelect(const ast::RangeSelectExpression& sel,
                                              const ConvertContext::Env& env) {
    ir::ExprPtr val = convert(sel.value(), env);
    if (sel.getSelectionKind() != ast::RangeSelectionKind::Simple && !evalConstInt(sel.left(), env)) {
        const auto choices = sliceChoices(sel, env);
        const uint32_t width = static_cast<uint32_t>(sel.type->getBitWidth());
        // A slice that is partly out of range reads as arbitrary, like its missing bits.
        auto isWhole = [&](const SliceChoice& c) { return c.hi - c.lo + 1 == width; };
        ir::ExprPtr acc;
        if (!choices.exhaustive ||
            !std::all_of(choices.slices.begin(), choices.slices.end(), isWhole))
            acc = outOfRangeRead(ir::Sort::bv(width), sel);
        for (const auto& c : choices.slices) {
            if (!isWhole(c))
                continue;
            ir::ExprPtr v = ir::mkExtract(val, c.hi, c.lo);
            acc = acc ? ir::mkIte(c.cond, v, acc) : v;
        }
        return acc;
    }
    auto [hiIdx, loIdx] = evalRangeBounds(sel, env);
    const uint32_t elemW = packedElementWidth(*sel.value().type);
    uint32_t lo = loIdx * elemW;
    uint32_t hi = (hiIdx + 1) * elemW - 1;
    return ir::mkExtract(val, hi, lo);
}

ir::ExprPtr ExprConverter::convertMemberAccess(const ast::MemberAccessExpression& mem,
                                               const ConvertContext::Env& env) {
    const auto& baseCanon = mem.value().type->getCanonicalType();
    if (baseCanon.kind == ast::SymbolKind::PackedStructType) {
        ir::ExprPtr base = convert(mem.value(), env);
        const auto& field = mem.member.as<ast::FieldSymbol>();
        uint32_t lo = static_cast<uint32_t>(field.bitOffset);
        uint32_t w = static_cast<uint32_t>(field.getType().getBitWidth());
        ir::ExprPtr extracted = ir::mkExtract(base, lo + w - 1, lo);
        if (auto sort = TypeConverter::typeToSort(field.getType()))
            return TypeConverter::coerceSort(extracted, *sort);
        return extracted;
    }

    if (baseCanon.kind == ast::SymbolKind::UnpackedStructType) {
        if (auto rp = tryResolvePath(mem, env))
            return ctx_.readSymbol(*rp->root, env, rp->unpackedPath);
        auto baseVals = convertAggregate(mem.value(), env);
        AggregatePath targetKey;
        targetKey.pushField(std::string(mem.member.name));
        for (const auto& [suf, val] : baseVals) {
            if (suf == targetKey)
                return val;
        }
        throw ConvertError("failed to resolve unpacked struct member: " + targetKey.str());
    }

    throw ConvertError("unsupported member access base type");
}

ir::ExprPtr ExprConverter::convertPackedAssignmentPattern(
    const ast::AssignmentPatternExpressionBase& pat, const ConvertContext::Env& env) {
    const auto& canon = pat.type->getCanonicalType();
    auto targetSort = TypeConverter::typeToSort(canon);
    if (!targetSort || !targetSort->isBV())
        throw ConvertError("unsupported assignment pattern in scalar context");

    auto elems = pat.elements();
    if (canon.kind == ast::SymbolKind::PackedStructType) {
        const auto& st = canon.as<ast::PackedStructType>();
        ir::ExprPtr acc = TypeConverter::defaultZero(*targetSort);
        uint32_t fieldIdx = 0;
        for (const auto& member : st.membersOfType<ast::FieldSymbol>()) {
            if (fieldIdx >= elems.size())
                throw ConvertError("packed struct assignment pattern field count mismatch");
            ir::ExprPtr fv = convert(*elems[fieldIdx++], env);
            uint32_t lo = static_cast<uint32_t>(member.bitOffset);
            uint32_t w = static_cast<uint32_t>(member.getType().getBitWidth());
            acc = TypeConverter::replaceSlice(acc, targetSort->width, lo + w - 1, lo, fv);
        }
        return acc;
    }

    if (canon.kind == ast::SymbolKind::PackedArrayType) {
        const auto& arr = canon.as<ast::PackedArrayType>();
        uint32_t elemW = static_cast<uint32_t>(arr.elementType.getBitWidth());
        std::vector<ir::ExprPtr> parts;
        parts.reserve(elems.size());
        for (const auto* e : elems)
            parts.push_back(TypeConverter::coerceSort(convert(*e, env), ir::Sort::bv(elemW, false)));
        if (parts.empty())
            return TypeConverter::defaultZero(*targetSort);
        return TypeConverter::coerceSort(ir::mkExpr(ir::Op::Concat, ir::Sort::bv(targetSort->width, false), std::move(parts)),
                                         *targetSort);
    }

    throw ConvertError("unsupported packed assignment pattern type");
}

ir::ExprPtr ExprConverter::convertSystemCall(const ast::CallExpression& call,
                                             const ConvertContext::Env& env) {
    auto name = call.getSubroutineName();
    auto args = call.arguments();

    // Any system function of constants, such as `$clog2(N)` or `$bits(x)`.
    // ($itor and $rtoi are exact here, unlike the evaluator, which uses doubles.)
    static const std::unordered_set<std::string_view> kNotFolded{
        "$past", "$rose", "$fell", "$stable", "$changed", "$itor", "$rtoi"};
    if (!kNotFolded.contains(name) && TypeConverter::typeToSort(*call.type)) {
        ast::EvalContext evalCtx(ctx_.topInstance());
        if (auto cv = call.eval(evalCtx); cv.isReal() || (cv.isInteger() && !cv.hasUnknown())) {
            return TypeConverter::coerceSort(TypeConverter::constantToIr(cv),
                                             *TypeConverter::typeToSort(*call.type));
        }
    }

    if ((name == "$countones" || name == "$onehot" || name == "$onehot0") && args.size() == 1) {
        ir::ExprPtr a = convert(*args[0], env);
        if (!a->sort.isBV())
            throw ConvertError(std::string(name) + " requires a bit-vector operand");
        const uint32_t w = a->sort.width;
        const ir::Sort intSort = ir::Sort::bv(32, true);
        std::vector<ir::ExprPtr> sums;
        for (uint32_t i = 0; i < w; ++i)
            sums.push_back(TypeConverter::coerceSort(ir::mkExtract(a, i, i), intSort));
        while (sums.size() > 1) { // balanced, so that wide vectors do not nest deeply
            std::vector<ir::ExprPtr> next;
            for (size_t i = 0; i + 1 < sums.size(); i += 2)
                next.push_back(ir::mkExpr(ir::Op::Add, intSort, {sums[i], sums[i + 1]}));
            if (sums.size() % 2 == 1)
                next.push_back(sums.back());
            sums = std::move(next);
        }
        if (name == "$countones")
            return sums[0];
        return ir::mkExpr(name == "$onehot" ? ir::Op::Eq : ir::Op::Le, ir::Sort::boolean(),
                          {sums[0], ir::mkBV(1, 32, /*isSigned=*/true)});
    }

    if (name == "$itor") {
        if (args.size() != 1)
            throw ConvertError("$itor expects 1 argument");
        ir::ExprPtr a = convert(*args[0], env);
        if (a->sort.isReal())
            return a;
        if (auto c = TypeConverter::tryEvalConstInt(a))
            return ir::mkReal(std::to_string(*c) + ".0");
        return ir::mkExpr(ir::Op::IntToReal, ir::Sort::real(), {a});
    }

    if (name == "size" || name == "$size") {
        if (args.empty())
            throw ConvertError(std::string(name) + " expects an array argument");
        const auto& canon = args[0]->type->getCanonicalType();
        if (canon.kind == ast::SymbolKind::DynamicArrayType) {
            if (const auto* nv = args[0]->as_if<ast::ValueExpressionBase>()) {
                if (auto sz = ctx_.findDynamicArraySize(&nv->symbol))
                    return ir::mkBV(*sz, 32, /*isSigned=*/true);
            }
            throw ConvertError("cannot statically determine dynamic array size");
        }
        if (canon.kind == ast::SymbolKind::FixedSizeUnpackedArrayType) {
            return ir::mkBV(canon.as<ast::FixedSizeUnpackedArrayType>().range.width(), 32,
                            /*isSigned=*/true);
        }
        if (canon.hasFixedRange())
            return ir::mkBV(canon.getFixedRange().width(), 32, /*isSigned=*/true);
        throw ConvertError("unsupported operand type for " + std::string(name));
    }

    if (name == "$rtoi") {
        if (args.size() != 1)
            throw ConvertError("$rtoi expects 1 argument");
        ir::ExprPtr a = TypeConverter::coerceSort(convert(*args[0], env), ir::Sort::real());
        return ir::mkExpr(ir::Op::RealToIntTrunc, ir::Sort::bv(32, true), {a});
    }

    if (name == "$signed") {
        if (args.size() != 1)
            throw ConvertError("$signed expects 1 argument");
        ir::ExprPtr a = convert(*args[0], env);
        if (!a->sort.isBV())
            throw ConvertError("$signed requires a bit-vector operand");
        return TypeConverter::coerceSort(a, ir::Sort::bv(a->sort.width, true));
    }

    if (name == "$unsigned") {
        if (args.size() != 1)
            throw ConvertError("$unsigned expects 1 argument");
        ir::ExprPtr a = convert(*args[0], env);
        if (!a->sort.isBV())
            throw ConvertError("$unsigned requires a bit-vector operand");
        return TypeConverter::coerceSort(a, ir::Sort::bv(a->sort.width, false));
    }

    if (name == "$past") {
        if (args.empty())
            throw ConvertError("$past expects at least 1 argument");
        int64_t ticks = 1;
        if (args.size() >= 2 && args[1]->kind != ast::ExpressionKind::EmptyArgument) {
            auto t = evalConstInt(*args[1], env);
            if (!t || *t <= 0)
                throw ConvertError("$past number of ticks must be a positive constant");
            if (*t > 64)
                throw ConvertError("$past number of ticks exceeds maximum supported bound (64)");
            ticks = *t;
        }
        ir::ExprPtr gate;
        if (args.size() >= 3 && args[2]->kind != ast::ExpressionKind::EmptyArgument) {
            gate = TypeConverter::toBool(convert(*args[2], env));
        }
        if (args.size() >= 4 && args[3]->kind != ast::ExpressionKind::EmptyArgument) {
            if (args[3]->kind != ast::ExpressionKind::ClockingEvent)
                throw ConvertError("unsupported clocking argument in $past");
            ctx_.recordSingleClockEvent(args[3]->as<ast::ClockingEventExpression>().timingControl);
        }
        ir::ExprPtr cur = convert(*args[0], env);
        for (int64_t i = 0; i < ticks; ++i) {
            auto monId = ctx_.synthesizeMonitor("past", cur->sort, /*init=*/nullptr, nullptr);
            ir::ExprPtr self = ts().ref(monId);
            ts().signals[monId].next = gate ? ir::mkIte(gate, cur, self) : cur;
            cur = self;
        }
        if (gate)
            ctx_.markUsedGatedPast(static_cast<uint32_t>(ticks), gate);
        else
            ctx_.markUsedPast(static_cast<uint32_t>(ticks));
        return cur;
    }

    if (name == "$rose" || name == "$fell" || name == "$stable" || name == "$changed") {
        if (args.empty())
            throw ConvertError(std::string(name) + " expects at least 1 argument");
        if (args.size() >= 2 && args[1]->kind != ast::ExpressionKind::EmptyArgument) {
            if (args[1]->kind != ast::ExpressionKind::ClockingEvent)
                throw ConvertError("unsupported clocking argument in " + std::string(name));
            ctx_.recordSingleClockEvent(args[1]->as<ast::ClockingEventExpression>().timingControl);
        }
        ir::ExprPtr cur = convert(*args[0], env);
        auto monId = ctx_.synthesizeMonitor("past", cur->sort, /*init=*/nullptr, cur);
        ir::ExprPtr prev = ts().ref(monId);
        ctx_.markUsedPast();

        if (name == "$stable")
            return ir::mkExpr(ir::Op::Eq, ir::Sort::boolean(), {cur, prev});
        if (name == "$changed")
            return ir::mkExpr(ir::Op::Ne, ir::Sort::boolean(), {cur, prev});

        auto lsbOf = [](const ir::ExprPtr& e) -> ir::ExprPtr {
            if (e->sort.isBV() && e->sort.width > 1)
                return ir::mkExtract(e, 0, 0);
            return TypeConverter::toBool(e);
        };
        ir::ExprPtr curBit = lsbOf(cur);
        ir::ExprPtr prevBit = lsbOf(prev);
        if (name == "$rose")
            return ir::mkAnd(ir::mkNot(prevBit), curBit);
        return ir::mkAnd(prevBit, ir::mkNot(curBit));
    }

    throw ConvertError("unsupported system function: " + std::string(name));
}

ExprConverter::LeafValueList ExprConverter::convertUserFunctionCall(
    const ast::CallExpression& call, const ConvertContext::Env& env) {
    if (!stmtConverter_)
        throw ConvertError("internal error: StmtConverter not wired for user function call");

    const auto* sub = std::get<const ast::SubroutineSymbol*>(call.subroutine);
    if (!sub)
        throw ConvertError("invalid subroutine call target");

    auto args = call.arguments();
    std::vector<LeafValueList> argVals;
    argVals.reserve(args.size());
    for (const auto* arg : args) {
        if (!arg || arg->kind == ast::ExpressionKind::EmptyArgument)
            throw ConvertError("missing argument in function call: " + std::string(sub->name));
        argVals.push_back(convertAggregate(*arg, env));
    }

    return stmtConverter_->convertFunctionCall(*sub, argVals, env);
}

} // namespace formalrnm::frontend
