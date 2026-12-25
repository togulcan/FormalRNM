// SPDX-License-Identifier: MIT
#include "substitution.hpp"

namespace formalrnm::ir {

ExprPtr Substitution::apply(const ExprPtr& e) {
    if (!e)
        return e;
    keepAlive_.push_back(e);
    return rewrite(e);
}

ExprPtr Substitution::rewrite(const ExprPtr& e) {
    if (const auto it = done_.find(e.get()); it != done_.end())
        return it->second;
    ExprPtr out = e;
    if (e->op == Op::Var) {
        if (auto replacement = lookup_(e->var()))
            out = std::move(replacement);
    } else if (!e->args.empty()) {
        std::vector<ExprPtr> args;
        args.reserve(e->args.size());
        for (const auto& arg : e->args)
            args.push_back(rewrite(arg));
        if (args != e->args)
            out = mkWithArgs(*e, std::move(args));
    }
    done_.emplace(e.get(), out);
    return out;
}

} // namespace formalrnm::ir
