// SPDX-License-Identifier: MIT
#include "ir_validator.hpp"

#include <cstdint>
#include <sstream>
#include <unordered_set>

namespace formalrnm::ir {

namespace {

bool sortCompatible(const Sort& a, const Sort& b) {
    if (a.kind != b.kind)
        return false;
    return a.isReal() || a.width == b.width;
}

bool validSort(const Sort& s) {
    return s.isReal() || s.width > 0;
}

void validateExpr(const TransitionSystem& ts, const ExprPtr& e, const std::string& ctx,
                  std::unordered_set<const Expr*>& visited, std::vector<std::string>& errors) {
    if (!e) {
        errors.push_back(ctx + ": null expression");
        return;
    }
    if (!visited.insert(e.get()).second)
        return;

    if (!validSort(e->sort))
        errors.push_back(ctx + ": invalid zero-width BitVec sort");

    for (const auto& arg : e->args)
        validateExpr(ts, arg, ctx, visited, errors);

    auto needArity = [&](size_t n) -> bool {
        if (e->args.size() != n) {
            errors.push_back(ctx + ": expected " + std::to_string(n) + " operands, got " +
                             std::to_string(e->args.size()));
            return false;
        }
        for (const auto& a : e->args) {
            if (!a)
                return false;
        }
        return true;
    };

    switch (e->op) {
        case Op::ConstBV:
            if (!e->sort.isBV() || !std::holds_alternative<std::vector<bool>>(e->payload) ||
                e->bits().size() != e->sort.width) {
                size_t bitLen = std::holds_alternative<std::vector<bool>>(e->payload)
                                    ? e->bits().size()
                                    : 0;
                errors.push_back(ctx + ": ConstBV bit length (" + std::to_string(bitLen) +
                                 ") does not match sort " + e->sort.str());
            }
            return;

        case Op::ConstReal:
            if (!e->sort.isReal() || !std::holds_alternative<std::string>(e->payload) ||
                e->text().empty())
                errors.push_back(ctx + ": ConstReal must have Real sort and non-empty text");
            return;

        case Op::Var:
            if (!std::holds_alternative<SignalId>(e->payload) || e->var() >= ts.signals.size()) {
                errors.push_back(ctx + ": Var references invalid or out-of-range SignalId");
                return;
            }
            if (!sortCompatible(e->sort, ts.signals[e->var()].sort)) {
                errors.push_back(ctx + ": Var sort " + e->sort.str() +
                                 " does not match signal '" + ts.signals[e->var()].name +
                                 "' sort " + ts.signals[e->var()].sort.str());
            }
            return;

        case Op::BitNot:
            if (needArity(1) &&
                (!e->sort.isBV() || !sortCompatible(e->sort, e->args[0]->sort))) {
                errors.push_back(ctx + ": BitNot sort mismatch");
            }
            return;

        case Op::Neg:
            if (needArity(1) && !sortCompatible(e->sort, e->args[0]->sort))
                errors.push_back(ctx + ": Neg sort mismatch");
            return;

        case Op::LogNot:
            if (needArity(1) && (!e->sort.isBV() || e->sort.width != 1))
                errors.push_back(ctx + ": LogNot must produce 1-bit boolean");
            return;

        case Op::RedAnd:
        case Op::RedOr:
        case Op::RedXor:
            if (needArity(1) &&
                (!e->args[0]->sort.isBV() || !e->sort.isBV() || e->sort.width != 1)) {
                errors.push_back(ctx + ": reduction op requires BV operand and 1-bit result");
            }
            return;

        case Op::Add:
        case Op::Sub:
        case Op::Mul:
        case Op::Div:
            if (needArity(2) && (!sortCompatible(e->args[0]->sort, e->args[1]->sort) ||
                                 !sortCompatible(e->sort, e->args[0]->sort))) {
                errors.push_back(ctx + ": arithmetic op sort mismatch (" + e->args[0]->sort.str() +
                                 ", " + e->args[1]->sort.str() + " -> " + e->sort.str() + ")");
            }
            return;

        case Op::Mod:
        case Op::BitAnd:
        case Op::BitOr:
        case Op::BitXor:
            if (needArity(2) &&
                (!e->sort.isBV() || !sortCompatible(e->args[0]->sort, e->args[1]->sort) ||
                 !sortCompatible(e->sort, e->args[0]->sort))) {
                errors.push_back(ctx + ": bitwise/mod op requires matching BV sorts");
            }
            return;

        case Op::Shl:
        case Op::LShr:
        case Op::AShr:
            if (needArity(2) &&
                (!e->sort.isBV() || !e->args[0]->sort.isBV() || !e->args[1]->sort.isBV() ||
                 e->sort.width != e->args[0]->sort.width)) {
                errors.push_back(ctx + ": shift op requires BV operands and LHS-matching width");
            }
            return;

        case Op::Eq:
        case Op::Ne:
        case Op::Lt:
        case Op::Le:
        case Op::Gt:
        case Op::Ge:
            if (needArity(2) && (!sortCompatible(e->args[0]->sort, e->args[1]->sort) ||
                                 !e->sort.isBV() || e->sort.width != 1)) {
                errors.push_back(ctx + ": comparison requires matching operand sorts and 1-bit "
                                       "result");
            }
            return;

        case Op::LogAnd:
        case Op::LogOr:
            if (needArity(2) && (!e->sort.isBV() || e->sort.width != 1))
                errors.push_back(ctx + ": logical op must produce 1-bit boolean");
            return;

        case Op::Ite:
            if (needArity(3) && (!sortCompatible(e->sort, e->args[1]->sort) ||
                                 !sortCompatible(e->sort, e->args[2]->sort))) {
                errors.push_back(ctx + ": Ite branch sorts (" + e->args[1]->sort.str() + ", " +
                                 e->args[2]->sort.str() + ") do not match result sort " +
                                 e->sort.str());
            }
            return;

        case Op::Concat: {
            if (e->args.empty()) {
                errors.push_back(ctx + ": Concat requires at least one operand");
                return;
            }
            uint64_t totalW = 0;
            for (const auto& a : e->args) {
                if (!a || !a->sort.isBV()) {
                    errors.push_back(ctx + ": Concat requires BV operands");
                    return;
                }
                totalW += a->sort.width;
            }
            if (!e->sort.isBV() || totalW != e->sort.width) {
                errors.push_back(ctx + ": Concat total width (" + std::to_string(totalW) +
                                 ") does not match sort " + e->sort.str());
            }
            return;
        }

        case Op::Extract:
            if (needArity(1)) {
                if (!e->args[0]->sort.isBV() || !e->sort.isBV() ||
                    !std::holds_alternative<SliceRange>(e->payload) || e->lo() > e->hi() ||
                    e->hi() >= e->args[0]->sort.width ||
                    e->sort.width != e->hi() - e->lo() + 1) {
                    errors.push_back(ctx + ": Extract [" + std::to_string(e->hi()) + ":" +
                                     std::to_string(e->lo()) + "] invalid for operand sort " +
                                     e->args[0]->sort.str() + " and result sort " + e->sort.str());
                }
            }
            return;

        case Op::ZExt:
        case Op::SExt:
            if (needArity(1) && (!e->args[0]->sort.isBV() || !e->sort.isBV()))
                errors.push_back(ctx + ": ZExt/SExt require BV operand and result");
            return;

        case Op::IntToReal:
            if (needArity(1) && (!e->args[0]->sort.isBV() || !e->sort.isReal()))
                errors.push_back(ctx + ": IntToReal requires BV operand and Real result");
            return;

        case Op::RealToIntTrunc:
        case Op::RealToIntRound:
            if (needArity(1) && (!e->args[0]->sort.isReal() || !e->sort.isBV()))
                errors.push_back(ctx + ": RealToInt requires Real operand and BV result");
            return;
    }
}

void collectSelfRefsInSubexpr(const ExprPtr& e, SignalId selfId, uint32_t totalW, uint32_t outLo,
                              uint32_t outHi, std::vector<std::vector<uint32_t>>& bitDeps,
                              std::unordered_set<const Expr*>& visited) {
    if (!e || !visited.insert(e.get()).second)
        return;
    if (e->op == Op::Extract && e->args.size() == 1 && e->args[0] && e->args[0]->op == Op::Var &&
        e->args[0]->var() == selfId) {
        for (uint32_t ob = outLo; ob <= outHi && ob < totalW; ++ob) {
            for (uint32_t ib = e->lo(); ib <= e->hi() && ib < totalW; ++ib)
                bitDeps[ob].push_back(ib);
        }
        return;
    }
    if (e->op == Op::Var && e->var() == selfId) {
        for (uint32_t ob = outLo; ob <= outHi && ob < totalW; ++ob) {
            for (uint32_t ib = 0; ib < totalW; ++ib)
                bitDeps[ob].push_back(ib);
        }
        return;
    }
    for (const auto& arg : e->args)
        collectSelfRefsInSubexpr(arg, selfId, totalW, outLo, outHi, bitDeps, visited);
}

void collectConcatBitDeps(const ExprPtr& e, SignalId selfId, uint32_t totalW, uint32_t outLo,
                          uint32_t outHi, std::vector<std::vector<uint32_t>>& bitDeps) {
    if (!e)
        return;
    if (e->op == Op::Concat) {
        uint32_t curHi = outHi;
        for (const auto& part : e->args) {
            uint32_t pw = part->sort.width;
            if (pw == 0 || curHi + 1 < pw)
                break;
            uint32_t partLo = curHi + 1 - pw;
            collectConcatBitDeps(part, selfId, totalW, partLo, curHi, bitDeps);
            if (partLo == 0)
                break;
            curHi = partLo - 1;
        }
        return;
    }
    std::unordered_set<const Expr*> visited;
    collectSelfRefsInSubexpr(e, selfId, totalW, outLo, outHi, bitDeps, visited);
}

bool hasBitLevelSelfLoop(const Signal& sig, SignalId selfId) {
    if (!sig.sort.isBV() || sig.sort.width == 0 || sig.sort.width > 128 || !sig.def)
        return true;
    const uint32_t w = sig.sort.width;
    std::vector<std::vector<uint32_t>> bitDeps(w);
    collectConcatBitDeps(sig.def, selfId, w, 0, w - 1, bitDeps);

    std::vector<uint8_t> color(w, 0);
    auto dfs = [&](auto&& self, uint32_t u) -> bool {
        color[u] = 1;
        for (uint32_t v : bitDeps[u]) {
            if (v >= w)
                continue;
            if (color[v] == 1)
                return true;
            if (color[v] == 0 && self(self, v))
                return true;
        }
        color[u] = 2;
        return false;
    };
    for (uint32_t b = 0; b < w; ++b) {
        if (color[b] == 0 && dfs(dfs, b))
            return true;
    }
    return false;
}

void collectWireDeps(const TransitionSystem& ts, const ExprPtr& e,
                     std::unordered_set<const Expr*>& visited, std::vector<SignalId>& deps) {
    if (!e || !visited.insert(e.get()).second)
        return;
    if (e->op == Op::Var) {
        if (e->var() < ts.signals.size() && ts.signals[e->var()].kind == SignalKind::Wire)
            deps.push_back(e->var());
        return;
    }
    for (const auto& a : e->args)
        collectWireDeps(ts, a, visited, deps);
}

void detectCombinationalLoops(const TransitionSystem& ts, std::vector<std::string>& errors) {
    const size_t n = ts.signals.size();
    // 0 = unvisited, 1 = on DFS stack, 2 = completely explored (acyclic).
    std::vector<uint8_t> color(n, 0);
    std::vector<SignalId> stack;
    std::vector<std::vector<SignalId>> adj(n);

    for (SignalId id = 0; id < n; ++id) {
        if (ts.signals[id].kind == SignalKind::Wire && ts.signals[id].def) {
            std::unordered_set<const Expr*> visitedExprs;
            std::vector<SignalId> rawDeps;
            collectWireDeps(ts, ts.signals[id].def, visitedExprs, rawDeps);
            std::unordered_set<SignalId> seen;
            for (SignalId v : rawDeps) {
                if (!seen.insert(v).second)
                    continue;
                if (v == id && !hasBitLevelSelfLoop(ts.signals[id], id))
                    continue;
                adj[id].push_back(v);
            }
        }
    }

    auto dfs = [&](auto&& self, SignalId u) -> bool {
        color[u] = 1;
        stack.push_back(u);
        for (SignalId v : adj[u]) {
            if (color[v] == 1) {
                // Reconstruct cycle path starting at v.
                std::ostringstream oss;
                oss << "combinational loop detected: ";
                bool started = false;
                for (SignalId node : stack) {
                    if (node == v)
                        started = true;
                    if (started)
                        oss << ts.signals[node].name << " -> ";
                }
                oss << ts.signals[v].name;
                errors.push_back(oss.str());
                return true;
            }
            if (color[v] == 0) {
                if (self(self, v))
                    return true;
            }
        }
        stack.pop_back();
        color[u] = 2;
        return false;
    };

    for (SignalId id = 0; id < n; ++id) {
        if (ts.signals[id].kind == SignalKind::Wire && color[id] == 0) {
            stack.clear();
            dfs(dfs, id);
        }
    }
}

} // namespace

IrValidator::IrValidator(const TransitionSystem& ts) : ts_(ts) {}

std::vector<std::string> IrValidator::validate() const {
    std::vector<std::string> errors;
    std::unordered_set<const Expr*> visitedExprs;

    for (SignalId id = 0; id < ts_.signals.size(); ++id) {
        const auto& sig = ts_.signals[id];
        std::string sigCtx = "signal '" + sig.name + "'";

        if (!validSort(sig.sort))
            errors.push_back(sigCtx + ": invalid zero-width BitVec sort");

        switch (sig.kind) {
            case SignalKind::Input:
                if (sig.def || sig.next || sig.init)
                    errors.push_back(sigCtx + ": Input signal must not have def, next, or init");
                break;

            case SignalKind::Wire:
                if (!sig.def) {
                    errors.push_back(sigCtx + ": Wire signal is missing a definition (def)");
                } else {
                    validateExpr(ts_, sig.def, sigCtx + ".def", visitedExprs, errors);
                    if (!sortCompatible(sig.def->sort, sig.sort)) {
                        errors.push_back(sigCtx + ": Wire def sort " + sig.def->sort.str() +
                                         " does not match signal sort " + sig.sort.str());
                    }
                }
                if (sig.next || sig.init)
                    errors.push_back(sigCtx + ": Wire signal must not have next or init");
                break;

            case SignalKind::State:
                if (sig.def)
                    errors.push_back(sigCtx + ": State signal must not have combinational def");
                if (sig.init) {
                    validateExpr(ts_, sig.init, sigCtx + ".init", visitedExprs, errors);
                    if (!sortCompatible(sig.init->sort, sig.sort)) {
                        errors.push_back(sigCtx + ": State init sort " + sig.init->sort.str() +
                                         " does not match signal sort " + sig.sort.str());
                    }
                }
                if (sig.next) {
                    validateExpr(ts_, sig.next, sigCtx + ".next", visitedExprs, errors);
                    if (!sortCompatible(sig.next->sort, sig.sort)) {
                        errors.push_back(sigCtx + ": State next sort " + sig.next->sort.str() +
                                         " does not match signal sort " + sig.sort.str());
                    }
                }
                break;
        }
    }

    for (const auto& prop : ts_.properties) {
        std::string propCtx = "property '" + prop.name + "'";
        if (!prop.cond) {
            errors.push_back(propCtx + ": missing condition expression");
        } else {
            validateExpr(ts_, prop.cond, propCtx + ".cond", visitedExprs, errors);
        }
        if (prop.enable)
            validateExpr(ts_, prop.enable, propCtx + ".enable", visitedExprs, errors);
        if (prop.antecedent)
            validateExpr(ts_, prop.antecedent, propCtx + ".antecedent", visitedExprs, errors);
    }

    detectCombinationalLoops(ts_, errors);
    return errors;
}

void IrValidator::validateOrThrow() const {
    auto errors = validate();
    if (errors.empty())
        return;
    std::ostringstream oss;
    oss << "IR validation failed (" << errors.size() << " error"
        << (errors.size() == 1 ? "" : "s") << "):";
    for (const auto& e : errors)
        oss << "\n  - " << e;
    throw IrValidationError(oss.str());
}

std::vector<std::string> validate(const TransitionSystem& ts) {
    return IrValidator(ts).validate();
}

void validateOrThrow(const TransitionSystem& ts) {
    IrValidator(ts).validateOrThrow();
}

} // namespace formalrnm::ir
