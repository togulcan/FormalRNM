// SPDX-License-Identifier: MIT
//
// Joins the paths of a conditional statement.
#pragma once

#include "ast_converter_base.hpp"
#include "exec_state.hpp"

namespace formalrnm::frontend {

/// Values of variables before the branches were converted, if they differ from the parent's.
struct InitialEnvs {
    const Env* thenEnv = nullptr;
    const Env* elseEnv = nullptr;
};

class BranchMerger : public AstConverterBase {
public:
    BranchMerger(ConvertContext& ctx, ProcessState& process) :
        AstConverterBase(ctx), process_(process) {}

    /// Updates `parent` to the state after `if (cond) thenBranch else elseBranch`.
    void merge(const ir::ExprPtr& cond, const Branch& thenBranch, const Branch& elseBranch,
               const ExecState& parent, const InitialEnvs& initial = {});

    /// Merges one kind of assignments. A variable that a branch did not assign has its value in
    /// `outEnv`, else in the branch's fallback, else that of the signal before this block. With
    /// `initial`, variables that neither branch changed are skipped.
    void mergeEnvs(const ir::ExprPtr& cond, const Env& thenEnv, const Env& elseEnv, Env& outEnv,
                   const Env& thenFallback, const Env& elseFallback,
                   const InitialEnvs& initial = {});

private:
    ir::ExprPtr currentValue(const EnvKey& key, const Env& env, const Env& outEnv,
                             const Env& fallback);

    ProcessState& process_;
};

} // namespace formalrnm::frontend
