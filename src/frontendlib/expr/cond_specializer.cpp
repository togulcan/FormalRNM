// SPDX-License-Identifier: MIT
#include "cond_specializer.hpp"

#include "cond_alias.hpp"
#include "real_arithmetic.hpp"

#include <cstddef>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace formalrnm::frontend {

namespace {

constexpr size_t kMaxSpecializeBudget = 2048;
constexpr size_t kMaxFacts = 16;

/// Collects atomic facts that follow from a condition, and applies them to expressions.
class CondSpecializer {
public:
    explicit CondSpecializer(const ir::TransitionSystem& ts) : ts_(ts) {}

    void assume(const ir::ExprPtr& cond, bool val);
    bool hasFacts() const { return !facts_.empty(); }
    bool exhausted() const { return budget_ == 0; }
    ir::ExprPtr rewrite(const ir::ExprPtr& e);

private:
    struct Fact {
        ir::ExprPtr atom;
        bool value = true;
    };

    std::optional<bool> valueOf(const ir::ExprPtr& e) const;
    ir::ExprPtr rewriteNode(const ir::ExprPtr& e);
    ir::ExprPtr rebuild(const ir::Expr& e, std::vector<ir::ExprPtr> args) const;

    const ir::TransitionSystem& ts_;
    std::vector<Fact> facts_;
    std::unordered_map<const ir::Expr*, ir::ExprPtr> memo_;
    size_t budget_ = kMaxSpecializeBudget;
};

void CondSpecializer::assume(const ir::ExprPtr& cond, bool val) {
    if (!cond || facts_.size() >= kMaxFacts)
        return;
    if (cond->op == ir::Op::LogNot && cond->args.size() == 1 &&
        cond->args[0]->sort == ir::Sort::boolean()) {
        assume(cond->args[0], !val);
        return;
    }
    if (cond->op == (val ? ir::Op::LogAnd : ir::Op::LogOr) && cond->args.size() == 2) {
        assume(cond->args[0], val);
        assume(cond->args[1], val);
        return;
    }
    if (!val && cond->op == ir::Op::Ite && cond->args.size() == 3) {
        // `c ? 1 : x` is false only if both `c` and `x` are, and `c ? x : 1` only if `c && !x`.
        for (const size_t arm : {size_t{1}, size_t{2}}) {
            if (cond->args[arm]->constBool() == true) {
                assume(cond->args[0], arm == 2);
                assume(cond->args[3 - arm], false);
                return;
            }
        }
    }
    ir::ExprPtr atom = peelWireAlias(ts_, cond);
    if (atom && atom->op == ir::Op::LogNot && atom->args.size() == 1 &&
        atom->args[0]->sort == ir::Sort::boolean()) {
        assume(atom->args[0], !val);
        return;
    }
    if (ir::isCondAtom(atom))
        facts_.push_back({std::move(atom), val});
}

std::optional<bool> CondSpecializer::valueOf(const ir::ExprPtr& e) const {
    if (!e || e->sort != ir::Sort::boolean())
        return std::nullopt;
    for (const auto& f : facts_) {
        if (sameCondViaAliases(ts_, e, f.atom))
            return f.value;
    }
    if (e->op == ir::Op::LogNot && e->args.size() == 1) {
        if (auto v = valueOf(e->args[0]))
            return !*v;
    }
    return std::nullopt;
}

ir::ExprPtr CondSpecializer::rewrite(const ir::ExprPtr& e) {
    if (!e || budget_ == 0)
        return e;
    if (auto it = memo_.find(e.get()); it != memo_.end())
        return it->second;
    --budget_;
    ir::ExprPtr res = rewriteNode(e);
    memo_.emplace(e.get(), res);
    return res;
}

ir::ExprPtr CondSpecializer::rewriteNode(const ir::ExprPtr& e) {
    if (auto v = valueOf(e))
        return *v ? ir::mkTrue() : ir::mkFalse();
    if (e->op == ir::Op::Ite && e->args.size() == 3) {
        if (auto v = valueOf(e->args[0]))
            return rewrite(*v ? e->args[1] : e->args[2]);
    }

    bool changed = false;
    std::vector<ir::ExprPtr> args;
    args.reserve(e->args.size());
    for (const auto& a : e->args) {
        args.push_back(rewrite(a));
        changed = changed || args.back() != a;
    }
    return changed ? rebuild(*e, std::move(args)) : e;
}

ir::ExprPtr CondSpecializer::rebuild(const ir::Expr& e, std::vector<ir::ExprPtr> args) const {
    switch (e.op) {
        case ir::Op::Ite:
            return ir::mkIte(std::move(args[0]), std::move(args[1]), std::move(args[2]));
        case ir::Op::LogNot: return ir::mkNot(std::move(args[0]));
        case ir::Op::LogAnd: return ir::mkAnd(std::move(args[0]), std::move(args[1]));
        case ir::Op::LogOr: return ir::mkOr(std::move(args[0]), std::move(args[1]));
        default: break;
    }
    if (args.size() == 2 && args[0]->sort.isReal() && args[1]->sort.isReal() &&
        RealArithmetic::supports(e.op))
        return RealArithmetic(ts_).build(e.op, args[0], args[1]);
    auto node = std::make_shared<ir::Expr>(e);
    node->args = std::move(args);
    return node;
}

} // namespace

void specializeUnderCond(const ir::TransitionSystem& ts, Env& env, const ir::ExprPtr& cond,
                         bool assumedVal) {
    CondSpecializer specializer(ts);
    specializer.assume(cond, assumedVal);
    if (!specializer.hasFacts())
        return;
    for (auto& [_, val] : env) {
        if (specializer.exhausted())
            break;
        val = specializer.rewrite(val);
    }
}

} // namespace formalrnm::frontend
