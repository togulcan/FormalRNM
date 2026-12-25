// SPDX-License-Identifier: MIT
//
// Records what drives each signal, and derives the kind and initial value of the signals from it.
#pragma once

#include "diagnostics.hpp"
#include "substitution.hpp"
#include "transition_system.hpp"

#include <string>
#include <vector>

namespace formalrnm::frontend {

/// Binds drivers in the order of conversion and rejects conflicting ones. What depends on *all*
/// drivers of a signal is decided at the end by `finalize*`, independent of source order.
class SignalDrivers {
public:
    SignalDrivers(ir::TransitionSystem& ts, Diagnostics& diag) :
        ts_(ts), diag_(diag),
        startValues_([this](ir::SignalId id) {
            return id < infos_.size() ? infos_[id].beforeStart : nullptr;
        }) {}

    void bindWire(ir::SignalId id, const ir::ExprPtr& rhs, const std::string& loc = {});
    void bindWireSlice(ir::SignalId id, uint32_t hi, uint32_t lo, const ir::ExprPtr& rhs,
                       const std::string& loc = {});
    void bindStateNext(ir::SignalId id, const ir::ExprPtr& val, const std::string& loc = {});
    void bindResetInit(ir::SignalId id, const ir::ExprPtr& val, const std::string& loc = {});
    /// Records an initial value from a declaration or from an `initial` block.
    void bindExplicitInit(ir::SignalId id, const ir::ExprPtr& val, bool fromVarDecl,
                          const std::string& loc = {});

    /// Records that a non-blocking assignment gives `id` its initial value, and the value `before`
    /// that code at time 0 reads.
    void bindValueBeforeStart(ir::SignalId id, const ir::ExprPtr& before);
    /// Replaces variables by the values that they have before these assignments take effect.
    void readAtStart(ir::ExprPtr& e);
    /// Records that a process with delays generates the clock `id`, which stays an input.
    void bindGeneratedClock(ir::SignalId id, const std::string& loc = {});
    /// The value that the declaration of the variable gives it, or null.
    ir::ExprPtr declaredInit(ir::SignalId id);

    /// Gives an arbitrary value to undriven bits of signals that are driven in part.
    void finalizeUndrivenBits();
    void finalizeInitializers();

private:
    struct DriverInfo {
        bool hasWholeWireDriver = false;
        std::vector<bool> drivenWireBits;
        bool hasStateNextDriver = false;
        bool isGeneratedClock = false;
        bool hasResetInit = false;
        bool hasVarInit = false;
        bool hasInitialBlockInit = false;
        ir::ExprPtr resetInit;
        ir::ExprPtr declaredInit;
        ir::ExprPtr explicitInit;
        ir::ExprPtr beforeStart; ///< Null unless a non-blocking assignment gives the value.
        std::string wireDriverLoc;
        std::string initLoc;

        bool hasWireDriver() const;
    };

    DriverInfo& info(ir::SignalId id);

    ir::TransitionSystem& ts_;
    Diagnostics& diag_;
    ir::Substitution startValues_;
    std::vector<DriverInfo> infos_; ///< May be shorter than the list of signals.
};

/// True if `e` does not depend on any signal.
bool isPureConstExpr(const ir::ExprPtr& e);

} // namespace formalrnm::frontend
