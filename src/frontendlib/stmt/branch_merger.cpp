// SPDX-License-Identifier: MIT
#include "branch_merger.hpp"

#include "type_converter.hpp"

#include <vector>

namespace formalrnm::frontend {

namespace {

bool unchanged(const EnvKey& key, const Env& env, const Env& initial) {
    const auto now = env.find(key);
    const auto before = initial.find(key);
    if (now == env.end() || before == initial.end())
        return now == env.end() && before == initial.end();
    return now->second == before->second;
}

} // namespace

void ReturnState::merge(const ir::ExprPtr& cond, const ReturnState& a, const ReturnState& b) {
    returned = ir::mkIte(cond, a.returned, b.returned);
    for (size_t i = 0; i < value.size(); ++i) {
        const ir::Sort sort = value[i].second->sort;
        value[i].second = ir::mkIte(cond, TypeConverter::coerceSort(a.value[i].second, sort),
                                    TypeConverter::coerceSort(b.value[i].second, sort));
    }
}

void BranchMerger::merge(const ir::ExprPtr& cond, const Branch& thenBranch,
                         const Branch& elseBranch, const ExecState& parent,
                         const InitialEnvs& initial) {
    mergeEnvs(cond, thenBranch.blocking, elseBranch.blocking, parent.blocking, parent.blocking,
              parent.blocking, initial);
    if (parent.isSequential) {
        mergeEnvs(cond, thenBranch.nba, elseBranch.nba, parent.nba, thenBranch.blocking,
                  elseBranch.blocking);
    }
    if (parent.ret)
        parent.ret->merge(cond, thenBranch.ret, elseBranch.ret);
}

ir::ExprPtr BranchMerger::currentValue(const EnvKey& key, const Env& env, const Env& outEnv,
                                       const Env& fallback) {
    for (const Env* e : {&env, &outEnv, &fallback}) {
        if (auto it = e->find(key); it != e->end())
            return it->second;
    }
    if (auto id = ctx_.findSignal(key)) {
        process_.heldSignals.insert(*id); // unassigned on this path: holds its old value
        return ts().ref(*id);
    }
    return nullptr;
}

void BranchMerger::mergeEnvs(const ir::ExprPtr& cond, const Env& thenEnv, const Env& elseEnv,
                             Env& outEnv, const Env& thenFallback, const Env& elseFallback,
                             const InitialEnvs& initial) {
    std::vector<EnvKey> keys;
    for (const auto& [k, _] : thenEnv)
        keys.push_back(k);
    for (const auto& [k, _] : elseEnv) {
        if (!thenEnv.contains(k))
            keys.push_back(k);
    }

    for (const auto& key : keys) {
        if (initial.thenEnv && initial.elseEnv && unchanged(key, thenEnv, *initial.thenEnv) &&
            unchanged(key, elseEnv, *initial.elseEnv))
            continue;
        ir::ExprPtr tVal = currentValue(key, thenEnv, outEnv, thenFallback);
        ir::ExprPtr fVal = currentValue(key, elseEnv, outEnv, elseFallback);
        if (!tVal && !fVal)
            continue;
        const ir::Sort sort = tVal ? tVal->sort : fVal->sort;
        if (!tVal)
            tVal = TypeConverter::defaultZero(sort);
        if (!fVal)
            fVal = TypeConverter::defaultZero(sort);
        outEnv[key] = ir::mkIte(cond, TypeConverter::coerceSort(tVal, sort),
                                TypeConverter::coerceSort(fVal, sort));
    }
}

} // namespace formalrnm::frontend
