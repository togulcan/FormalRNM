// SPDX-License-Identifier: MIT
#include "cond_alias.hpp"

namespace formalrnm::frontend {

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

} // namespace formalrnm::frontend
