// SPDX-License-Identifier: MIT
#include "bit_dependency.hpp"

#include <cstdint>
#include <unordered_set>
#include <vector>

namespace formalrnm::ir {

namespace {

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

} // namespace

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

} // namespace formalrnm::ir
