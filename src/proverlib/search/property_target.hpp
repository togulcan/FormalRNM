// SPDX-License-Identifier: MIT
// The design in which one property is checked.
#pragma once

#include "coi.hpp"
#include "ir.hpp"
#include "trace.hpp"

#include <cstdint>
#include <optional>

namespace formalrnm::prover {

/// A property of a design, either in the complete design or, with COI enabled, in a copy that
/// is pruned to what the property depends on.
class PropertyTarget {
public:
    PropertyTarget(const ir::TransitionSystem& origTs, const ir::Property& origProp,
                   bool enableCoi);

    // `ts_` may point into `coi_`.
    PropertyTarget(const PropertyTarget&) = delete;
    PropertyTarget& operator=(const PropertyTarget&) = delete;

    const ir::TransitionSystem& ts() const { return *ts_; }
    const ir::Property& property() const { return *prop_; }

    /// Turns a trace of `ts()` into a trace of the complete design.
    Counterexample lift(Counterexample trace, uint32_t timeoutMs) const;

private:
    const ir::TransitionSystem& origTs_;
    std::optional<CoiResult> coi_;
    const ir::TransitionSystem* ts_;
    const ir::Property* prop_;
};

} // namespace formalrnm::prover
