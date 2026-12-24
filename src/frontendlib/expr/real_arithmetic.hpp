// SPDX-License-Identifier: MIT
//
// Construction of Real arithmetic that stays within linear arithmetic where possible.
#pragma once

#include "transition_system.hpp"

namespace formalrnm::frontend {

/// Builds `l op r` with exact algebraic simplification, and moves the operation into bounded
/// if-then-else trees of constants. This eliminates dead `/0` branches and keeps
/// constant-resistance EEnet resolution in QF_LRA.
class RealArithmetic {
public:
    explicit RealArithmetic(const ir::TransitionSystem& ts) : ts_(ts) {}

    /// `op` is an arithmetic operator (result sort Real) or a comparison (result sort Bool).
    ir::ExprPtr build(ir::Op op, const ir::ExprPtr& l, const ir::ExprPtr& r) const;

    /// True if `build` handles this operator.
    static bool supports(ir::Op op);

private:
    /// For `TransitionSystem::floatingPoint`: rewrites nothing, and folds constants with rounding.
    static ir::ExprPtr buildRounded(ir::Op op, const ir::ExprPtr& l, const ir::ExprPtr& r);
    ir::ExprPtr mergeOrDistributeIte(ir::Op op, const ir::ExprPtr& l, const ir::ExprPtr& r) const;

    const ir::TransitionSystem& ts_;
};

} // namespace formalrnm::frontend
