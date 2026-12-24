// SPDX-License-Identifier: MIT
#include "logic_detector.hpp"

#include "expr_visitor.hpp"

namespace formalrnm::smt {

namespace {

/// Collects which theories occur in the expressions that are fed to `scan`.
class LogicDetector {
public:
    void addSignal(const ir::Signal& sig) {
        (sig.sort.isReal() ? hasReal_ : hasBV_) = true;
        sig.forEachExpr([this](const ir::ExprPtr& e) { scan(e, false); });
    }

    void addProperty(const ir::Property& p) {
        p.forEachExpr([this](const ir::ExprPtr& e) { scan(e, true); });
    }

    std::string logic() const {
        if (hasBridge_ || (hasBV_ && hasReal_))
            return "ALL";
        if (hasReal_)
            return hasNonlinearReal_ ? "QF_NRA" : "QF_LRA";
        return "QF_BV";
    }

private:
    /// `boolCtx`: the expression is emitted as an SMT `Bool` and not as a one-bit vector.
    void scan(const ir::ExprPtr& e, bool boolCtx);

    bool hasBV_ = false;
    bool hasReal_ = false;
    bool hasBridge_ = false;
    bool hasNonlinearReal_ = false;
    ir::VisitedSet visitedVal_;
    ir::VisitedSet visitedBool_;
};

void LogicDetector::scan(const ir::ExprPtr& e, bool boolCtx) {
    if (!e || !(boolCtx ? visitedBool_ : visitedVal_).insert(e.get()).second)
        return;

    using ir::Op;
    if (e->sort.isReal())
        hasReal_ = true;

    if (e->op == Op::IntToReal || e->op == Op::RealToIntRound || e->op == Op::RealToIntTrunc) {
        hasBridge_ = true;
        hasBV_ = true;
        hasReal_ = true;
    }

    if (e->sort.isReal()) {
        if (e->op == Op::Mul && e->args.size() == 2 &&
            e->args[0]->op != Op::ConstReal && e->args[1]->op != Op::ConstReal) {
            hasNonlinearReal_ = true;
        }
        if (e->op == Op::Div && e->args.size() == 2 && e->args[1]->op != Op::ConstReal) {
            hasNonlinearReal_ = true;
        }
    }

    switch (e->op) {
        case Op::ConstReal:
            hasReal_ = true;
            return;
        case Op::ConstBV:
            if (!(boolCtx && e->sort.width == 1))
                hasBV_ = true;
            return;
        case Op::Var:
            if (e->sort.isBV())
                hasBV_ = true;
            return;
        case Op::LogNot:
        case Op::LogAnd:
        case Op::LogOr:
            if (!boolCtx)
                hasBV_ = true;
            for (const auto& a : e->args)
                scan(a, true);
            return;
        case Op::Eq:
        case Op::Ne:
        case Op::Lt:
        case Op::Le:
        case Op::Gt:
        case Op::Ge:
            if (!boolCtx)
                hasBV_ = true;
            for (const auto& a : e->args)
                scan(a, false);
            return;
        case Op::Ite:
            if (e->sort.isBV() && !boolCtx)
                hasBV_ = true;
            if (!e->args.empty())
                scan(e->args[0], true);
            for (size_t i = 1; i < e->args.size(); ++i)
                scan(e->args[i], false);
            return;
        default:
            if (e->sort.isBV())
                hasBV_ = true;
            for (const auto& a : e->args)
                scan(a, false);
            return;
    }
}

} // namespace

std::string detectLogic(const ir::TransitionSystem& ts, bool includeAssumes) {
    LogicDetector detector;
    for (const auto& sig : ts.signals)
        detector.addSignal(sig);
    for (const auto& p : ts.properties) {
        if (includeAssumes || p.kind != ir::Property::Kind::Assume)
            detector.addProperty(p);
    }
    return detector.logic();
}

} // namespace formalrnm::smt
