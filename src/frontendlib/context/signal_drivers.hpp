// SPDX-License-Identifier: MIT
//
// Records what drives each signal, and derives the kind and initial value of the signals from it.
#pragma once

#include "diagnostics.hpp"
#include "transition_system.hpp"

#include <string>
#include <vector>

namespace formalrnm::frontend {

/// Binds drivers in the order of conversion and rejects conflicting ones. What depends on *all*
/// drivers of a signal is decided at the end by `finalize*`, independent of source order.
class SignalDrivers {
public:
    SignalDrivers(ir::TransitionSystem& ts, Diagnostics& diag) : ts_(ts), diag_(diag) {}

    void bindWire(ir::SignalId id, const ir::ExprPtr& rhs, const std::string& loc = {});
    void bindWireSlice(ir::SignalId id, uint32_t hi, uint32_t lo, const ir::ExprPtr& rhs,
                       const std::string& loc = {});
    void bindStateNext(ir::SignalId id, const ir::ExprPtr& val, const std::string& loc = {});
    void bindResetInit(ir::SignalId id, const ir::ExprPtr& val, const std::string& loc = {});
    /// Records an initial value from a declaration or from an `initial` block.
    void bindExplicitInit(ir::SignalId id, const ir::ExprPtr& val, bool fromVarDecl,
                          const std::string& loc = {});

    /// Gives an arbitrary value to undriven bits of signals that are driven in part.
    void finalizeUndrivenBits();
    void finalizeInitializers();

private:
    struct DriverInfo {
        bool hasWholeWireDriver = false;
        std::vector<bool> drivenWireBits;
        bool hasStateNextDriver = false;
        bool hasResetInit = false;
        bool hasVarInit = false;
        bool hasInitialBlockInit = false;
        ir::ExprPtr resetInit;
        ir::ExprPtr explicitInit;
        std::string wireDriverLoc;
        std::string initLoc;

        bool hasWireDriver() const;
    };

    DriverInfo& info(ir::SignalId id);

    ir::TransitionSystem& ts_;
    Diagnostics& diag_;
    std::vector<DriverInfo> infos_; ///< May be shorter than the list of signals.
};

/// True if `e` does not depend on any signal.
bool isPureConstExpr(const ir::ExprPtr& e);

} // namespace formalrnm::frontend
