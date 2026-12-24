// SPDX-License-Identifier: MIT
// Whether the precondition of an assertion was ever met.
#pragma once

#include "report.hpp"
#include "unrolling_session.hpp"

#include <cstdint>
#include <string>

namespace formalrnm::prover {

class TriggerTracker {
public:
    bool triggered() const { return triggered_; }
    void markTriggered() { triggered_ = true; }

    /// Asks whether `prop` can trigger at cycle `t`, unless it already did.
    void check(UnrollingSession& session, const ir::Property& prop, uint32_t t);

    /// Marks `res` as vacuous for the reason `whyVacuous`, or as undecided if the solver gave up,
    /// and appends that to the detail of `res`. Does nothing if the assertion triggered.
    void reportTo(PropertyResult& res, const std::string& whyVacuous) const;

private:
    bool triggered_ = false;
    bool unknown_ = false;
    std::string unknownReason_;
};

} // namespace formalrnm::prover
