// SPDX-License-Identifier: MIT
//
// Bounded Model Checking (BMC) engine backed by Z3 (QF_BV + QF_LRA).
#pragma once

#include "formalrnm/ir.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace formalrnm {

struct BmcOptions {
    uint32_t depth = 10;                ///< Maximum unrolling depth (cycles 0..depth-1).
    std::optional<std::string> property; ///< If set, check only the named assertion.
    bool showMonitors = false;          ///< Include internal monitor signals in traces.
};

enum class CheckStatus : uint8_t {
    Pass,    ///< UNSAT up to `depth`.
    Fail,    ///< SAT: counterexample found at `failCycle`.
    Unknown, ///< Solver returned unknown (e.g. timeout or nonlinear real arithmetic).
};

inline const char* toString(CheckStatus s) {
    switch (s) {
        case CheckStatus::Pass: return "PASS";
        case CheckStatus::Fail: return "FAIL";
        case CheckStatus::Unknown: return "UNKNOWN";
    }
    return "?";
}

/// Signal values for a single cycle in a counterexample trace.
struct TraceCycle {
    uint32_t cycle = 0;
    /// Indexed by `ir::SignalId`, formatted as human-readable values (e.g. "1'b1", "2.48").
    std::vector<std::string> values;
};

struct Counterexample {
    uint32_t failCycle = 0;
    std::vector<TraceCycle> cycles;
};

struct PropertyResult {
    std::string name;
    std::string location;
    CheckStatus status = CheckStatus::Unknown;
    std::optional<Counterexample> cex;
    std::string detail;
};

struct BmcReport {
    uint32_t depth = 0;
    std::vector<PropertyResult> results;

    bool allPassed() const {
        for (const auto& r : results)
            if (r.status != CheckStatus::Pass)
                return false;
        return true;
    }
};

/// Runs bounded model checking on all (or selected) assertions in `ts`.
BmcReport check(const ir::TransitionSystem& ts, const BmcOptions& options = {});

/// Formats a counterexample as an aligned cycle-by-cycle text table.
std::string formatTrace(const ir::TransitionSystem& ts, const Counterexample& cex,
                        bool includeMonitors = false);

} // namespace formalrnm
