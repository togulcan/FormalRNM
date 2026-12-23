// SPDX-License-Identifier: MIT
//
// Verification engine options, typed counterexample values, and report types.
#pragma once

#include "ir.hpp"

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace formalrnm {

enum class Engine : uint8_t {
    Bmc,        ///< Bounded Model Checking up to `depth` cycles.
    KInduction, ///< Unbounded k-Induction (base case + inductive step up to `depth`).
    Spacer,     ///< BMC up to `depth`, then unbounded invariant search with Z3's Spacer (IC3/PDR).
};

inline const char* toString(Engine e) {
    switch (e) {
        case Engine::Bmc: return "bmc";
        case Engine::KInduction: return "kinduction";
        case Engine::Spacer: return "spacer";
    }
    return "?";
}

/// Engine names for error messages.
inline constexpr std::string_view kEngineNames = "'bmc', 'kinduction', or 'spacer'";

inline std::optional<Engine> engineFromString(std::string_view s) {
    if (s == "bmc")
        return Engine::Bmc;
    if (s == "kinduction" || s == "k-induction" || s == "ind")
        return Engine::KInduction;
    if (s == "spacer")
        return Engine::Spacer;
    return std::nullopt;
}

struct CheckOptions {
    uint32_t depth = 10;                 ///< Maximum unrolling depth (BMC) or max k (k-Induction).
    std::optional<std::string> property; ///< If set, check only the named assert/cover property.
    bool showMonitors = false;           ///< Include internal monitor signals in traces.
    Engine engine = Engine::Bmc;         ///< Verification engine to run.
    bool enableCoi = true;               ///< Prune signals outside Cone of Influence before solving.
    bool checkVacuity = true;            ///< Check assumption consistency and assertion trigger reachability.
    bool strictVacuity = false;          ///< Treat inconsistent assumptions / vacuous assertions as failures.
    bool simplePath = true;              ///< Add state-distinctness (simple-path) constraints in k-Induction.
    uint32_t timeoutMs = 0;              ///< Per-solver-call timeout in milliseconds (0 = unlimited).
    uint64_t rlimit = 0;                 ///< Per-solver-call Z3 resource limit (0 = unlimited).
    uint32_t jobs = 1;                   ///< Parallel worker threads across properties (0 = auto, 1 = serial).
};

enum class CheckStatus : uint8_t {
    Pass,        ///< Bounded assert: UNSAT up to `depth` (no counterexample within bound).
    Proven,      ///< Unbounded assert: proven for ALL cycles (0..infinity) by an unbounded engine.
    Fail,        ///< Assert SAT: counterexample found at `failCycle`.
    Covered,     ///< Cover SAT: witness trace found at `failCycle`.
    Unreachable, ///< Cover UNSAT: never reached within `depth`.
    Unknown,     ///< Solver returned unknown (e.g. timeout or nonlinear real arithmetic).
};

inline const char* toString(CheckStatus s) {
    switch (s) {
        case CheckStatus::Pass: return "PASS";
        case CheckStatus::Proven: return "PROVEN";
        case CheckStatus::Fail: return "FAIL";
        case CheckStatus::Covered: return "COVERED";
        case CheckStatus::Unreachable: return "UNREACHABLE";
        case CheckStatus::Unknown: return "UNKNOWN";
    }
    return "?";
}

/// Concrete typed signal value extracted from a Z3 counterexample model.
/// Keeps exact bit-strings for BitVec and exact rational/decimal + double
/// approximation for Real so VCD writers and Python bindings never need to
/// re-parse formatted text.
struct TraceValue {
    ir::Sort::Kind kind = ir::Sort::Kind::BitVec;
    bool unknown = false; ///< True when signal could not be reconstructed (rendered as '?' / 'x').
    std::string bits;     ///< MSB-first binary digits for BitVec (e.g. "1010", or "xxxx").
    std::string rational; ///< Exact Z3 rational or decimal text for Real (e.g. "121/50", "?").
    double approx = 0.0;  ///< Floating-point approximation for Real (NaN when unknown).

    static TraceValue bv(std::string msbFirstBits) {
        TraceValue v;
        v.kind = ir::Sort::Kind::BitVec;
        v.bits = std::move(msbFirstBits);
        return v;
    }

    static TraceValue real(std::string exactText, double approxVal) {
        TraceValue v;
        v.kind = ir::Sort::Kind::Real;
        v.rational = std::move(exactText);
        v.approx = approxVal;
        return v;
    }

    static TraceValue unknownBV(uint32_t width) {
        TraceValue v;
        v.kind = ir::Sort::Kind::BitVec;
        v.unknown = true;
        v.bits.assign(width, 'x');
        return v;
    }

    static TraceValue unknownReal() {
        TraceValue v;
        v.kind = ir::Sort::Kind::Real;
        v.unknown = true;
        v.rational = "?";
        v.approx = std::numeric_limits<double>::quiet_NaN();
        return v;
    }

    bool isReal() const { return kind == ir::Sort::Kind::Real; }
    bool isBV() const { return kind == ir::Sort::Kind::BitVec; }
    bool isUnknown() const { return unknown; }

    /// Human-readable representation (e.g. "4'b1010", "2.42", or "?" when unknown).
    std::string str() const {
        if (unknown)
            return "?";
        if (isReal())
            return rational;
        return std::to_string(bits.size()) + "'b" + bits;
    }

    /// Parses bit-vector value into uint64_t (returns nullopt for Real, unknown, or width > 64).
    std::optional<uint64_t> asUint64() const {
        if (unknown || !isBV() || bits.empty() || bits.size() > 64)
            return std::nullopt;
        uint64_t out = 0;
        for (char c : bits) {
            if (c != '0' && c != '1')
                return std::nullopt;
            out = (out << 1) | static_cast<uint64_t>(c - '0');
        }
        return out;
    }
};

/// Signal values for a single cycle in a counterexample or witness trace.
struct TraceCycle {
    uint32_t cycle = 0;
    /// Indexed by `ir::SignalId`.
    std::vector<TraceValue> values;
};

struct Counterexample {
    uint32_t failCycle = 0;
    std::vector<TraceCycle> cycles;
    bool hasUnknownSignals = false; ///< True if COI witness lifting could not reconstruct pruned signals.
    std::string warning;            ///< Diagnostic explaining why pruned signals are marked '?'.
};

struct PropertyResult {
    ir::Property::Kind kind = ir::Property::Kind::Assert;
    std::string name;
    std::string location;
    CheckStatus status = CheckStatus::Unknown;
    std::optional<Counterexample> cex; ///< Counterexample (Fail) or witness (Covered).
    std::optional<uint32_t> inductionK; ///< Induction depth k when status == Proven.
    bool vacuous = false;               ///< True when an assertion's trigger was never reachable.
    bool vacuityUnknown = false;        ///< True when Z3 returned unknown during trigger check.
    std::string detail;

    bool isCover() const { return kind == ir::Property::Kind::Cover; }
    bool covered() const { return status == CheckStatus::Covered; }
    bool passed() const {
        return status == CheckStatus::Pass || status == CheckStatus::Proven ||
               status == CheckStatus::Covered;
    }
    bool proven() const { return status == CheckStatus::Proven; }
};

struct CheckReport {
    uint32_t depth = 0;
    Engine engine = Engine::Bmc;
    std::vector<PropertyResult> results;
    bool transitionRelationConsistent = true;
    std::optional<uint32_t> trConflictCycle;
    bool assumptionsConsistent = true;
    std::optional<uint32_t> assumeConflictCycle;
    bool strictVacuity = false;
    std::vector<std::string> warnings;

    bool hasVacuousProperties() const {
        for (const auto& r : results) {
            if (!r.isCover() && r.vacuous)
                return true;
        }
        return false;
    }

    bool hasUnknown() const {
        for (const auto& r : results) {
            if (r.status == CheckStatus::Unknown)
                return true;
        }
        return false;
    }

    bool allPassed() const {
        if (!transitionRelationConsistent)
            return false;
        if (strictVacuity && (!assumptionsConsistent || hasVacuousProperties()))
            return false;
        for (const auto& r : results) {
            if (!r.passed())
                return false;
        }
        return true;
    }

    bool allProven() const {
        if (!transitionRelationConsistent)
            return false;
        if (results.empty())
            return true;
        if (strictVacuity && (!assumptionsConsistent || hasVacuousProperties()))
            return false;
        bool hasAssert = false;
        for (const auto& r : results) {
            if (r.isCover()) {
                if (!r.covered())
                    return false;
            } else {
                hasAssert = true;
                if (!r.proven())
                    return false;
            }
        }
        return hasAssert;
    }
};

struct PropertyVacuity {
    std::string name;
    std::string location;
    bool triggered = false;
    bool triggerUnknown = false;
    std::optional<uint32_t> firstTriggerCycle;
    std::optional<Counterexample> witness;
    std::string detail;
};

struct VacuityReport {
    uint32_t depth = 0;
    bool transitionRelationConsistent = true;
    std::optional<uint32_t> trConflictCycle;
    bool assumptionsConsistent = true;
    std::optional<uint32_t> assumeConflictCycle;
    std::vector<PropertyVacuity> properties;
    std::vector<std::string> warnings;

    bool hasVacuousProperties() const {
        for (const auto& p : properties) {
            if (!p.triggered && !p.triggerUnknown)
                return true;
        }
        return false;
    }

    bool hasUnknownVacuity() const {
        for (const auto& p : properties) {
            if (p.triggerUnknown)
                return true;
        }
        return false;
    }

    bool ok() const {
        return transitionRelationConsistent && assumptionsConsistent && !hasVacuousProperties() &&
               !hasUnknownVacuity();
    }
};

} // namespace formalrnm
