// SPDX-License-Identifier: MIT
#include "signal_remapper.hpp"

#include <stdexcept>
#include <utility>

namespace formalrnm::ir {

ExprPtr SignalRemapper::remap(const ExprPtr& e) {
    roots_.push_back(e);
    return remapNode(e);
}

ExprPtr SignalRemapper::remapNode(const ExprPtr& e) {
    if (!e || e->isConst())
        return e;
    if (auto it = memo_.find(e.get()); it != memo_.end())
        return it->second;

    ExprPtr res = e;
    if (e->op == Op::Var) {
        const auto& id = newId_.at(e->var());
        if (!id)
            throw std::logic_error("reference to a removed signal");
        res = mkVar(*id, e->sort);
    } else {
        std::vector<ExprPtr> args;
        args.reserve(e->args.size());
        bool changed = false;
        for (const auto& a : e->args) {
            args.push_back(remapNode(a));
            changed = changed || args.back() != a;
        }
        if (changed) {
            auto node = std::make_shared<Expr>(*e);
            node->args = std::move(args);
            res = std::move(node);
        }
    }
    memo_.emplace(e.get(), res);
    return res;
}

} // namespace formalrnm::ir
