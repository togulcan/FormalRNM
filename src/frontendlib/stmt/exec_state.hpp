// SPDX-License-Identifier: MIT
//
// The state that procedural statements read and update while they are executed symbolically.
#pragma once

#include "env.hpp"
#include "expr.hpp"

#include <cstdint>
#include <unordered_set>
#include <utility>

namespace formalrnm::frontend {

/// The kind of code being converted, which decides what an unassigned local variable holds.
enum class Region : uint8_t {
    Combinational,
    Clocked, ///< Static locals keep their value from one execution to the next.
    Initial, ///< Executes once.
    Function,
};

/// State of the process or function being converted, which all of its statements share.
struct ProcessState {
    Region region = Region::Combinational;
    /// Signals whose previous value was carried through some path of the converted statements
    /// (not assigned on all paths, or only partially assigned).
    std::unordered_set<ir::SignalId> heldSignals;
    /// The non-blocking assignments made so far, if this is clocked code.
    const Env* pendingNba = nullptr;
    uint32_t callDepth = 0;
    /// An `initial` block has passed a delay, so its variables have no time-0 value any more.
    bool afterDelay = false;
};

/// Whether a subroutine has returned, and with which value.
struct ReturnState {
    ir::ExprPtr returned = ir::mkFalse(); ///< 1-bit guard tracking whether a return has executed.
    LeafValueList value;                  ///< Flattened leaf return value.

    bool hasReturned() const { return returned->constBool() == true; }
    /// Becomes `cond ? a : b`.
    void merge(const ir::ExprPtr& cond, const ReturnState& a, const ReturnState& b);
};

/// The point that symbolic execution has reached on one path.
struct ExecState {
    Env& blocking;              ///< Current values of variables.
    Env& nba;                   ///< Values that non-blocking assignments will take effect with.
    ir::ExprPtr pathCond;       ///< Condition under which this path executes.
    bool isSequential = false;  ///< Clocked code, where `<=` is allowed.
    ReturnState* ret = nullptr; ///< Null outside of subroutines.

    bool hasReturned() const { return ret && ret->hasReturned(); }
    ExecState withPath(ir::ExprPtr cond) const {
        return {blocking, nba, std::move(cond), isSequential, ret};
    }
};

/// A copy of the state for one branch of a conditional statement. It is merged again with
/// `BranchMerger`.
class Branch {
public:
    Branch(const ExecState& parent, const ir::ExprPtr& cond) :
        blocking(parent.blocking), nba(parent.nba), ret(parent.ret ? *parent.ret : ReturnState{}),
        state{blocking, nba, ir::mkAnd(parent.pathCond, cond), parent.isSequential,
              parent.ret ? &ret : nullptr} {}

    Branch(const Branch&) = delete;
    Branch& operator=(const Branch&) = delete;

    Env blocking;
    Env nba;
    ReturnState ret;
    ExecState state; ///< Refers to the members above.
};

} // namespace formalrnm::frontend
