// SPDX-License-Identifier: MIT
#include "loop_counters.hpp"

#include <slang/ast/ASTVisitor.h>

#include <algorithm>
#include <utility>
#include <vector>

namespace formalrnm::frontend {

namespace ast = slang::ast;

namespace {

class LoopCounterFinder : public ast::ASTVisitor<LoopCounterFinder, ast::VisitFlags::AllGood> {
public:
    void handle(const ast::ForLoopStatement& loop) {
        const size_t numOuter = active_.size();
        for (const auto* var : loop.loopVars) {
            if (var && var->getInitializer())
                var->getInitializer()->visit(*this);
        }
        for (const auto* init : loop.initializers) {
            const auto* assign = init->as_if<ast::AssignmentExpression>();
            const auto* target =
                assign ? assign->left().as_if<ast::NamedValueExpression>() : nullptr;
            if (!target || assign->isCompound() || !isCandidate(target->symbol)) {
                init->visit(*this);
                continue;
            }
            assign->right().visit(*this);
            // An inner loop that reuses the counter of an outer loop changes the outer one.
            if (isActive(target->symbol))
                others_.insert(&target->symbol);
            counters_.insert(&target->symbol);
            active_.push_back(&target->symbol);
        }
        if (loop.stopExpr)
            loop.stopExpr->visit(*this);
        for (const auto* step : loop.steps)
            step->visit(*this);
        loop.body.visit(*this);
        active_.resize(numOuter);
    }

    void handle(const ast::ValueExpressionBase& expr) {
        if (!isActive(expr.symbol))
            others_.insert(&expr.symbol);
    }

    /// A concurrent assertion samples the variable itself, not its value in this iteration.
    void handle(const ast::ConcurrentAssertionStatement& stmt) {
        const auto outer = std::exchange(active_, {});
        visitDefault(stmt);
        active_ = outer;
    }

    std::unordered_set<const ast::Symbol*> take() {
        std::erase_if(counters_, [&](const auto* sym) { return others_.contains(sym); });
        return std::move(counters_);
    }

private:
    static bool isCandidate(const ast::ValueSymbol& sym) {
        const auto scope = sym.getParentScope()->asSymbol().kind;
        const bool isModuleLevel =
            scope == ast::SymbolKind::InstanceBody || scope == ast::SymbolKind::GenerateBlock;
        return isModuleLevel && sym.kind == ast::SymbolKind::Variable &&
               sym.getType().isIntegral() && !sym.getInitializer() && !sym.getFirstPortBackref();
    }

    bool isActive(const ast::Symbol& sym) const {
        return std::ranges::find(active_, &sym) != active_.end();
    }

    std::vector<const ast::Symbol*> active_; ///< Counters of the loops around the current node.
    std::unordered_set<const ast::Symbol*> counters_;
    std::unordered_set<const ast::Symbol*> others_; ///< Used in some other way as well.
};

} // namespace

std::unordered_set<const ast::Symbol*> findLoopCounters(const ast::InstanceSymbol& top) {
    LoopCounterFinder finder;
    top.body.visit(finder);
    return finder.take();
}

} // namespace formalrnm::frontend
