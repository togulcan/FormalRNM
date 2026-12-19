// SPDX-License-Identifier: MIT
//
// Formal verification engines (BMC and unbounded k-Induction) backed by Z3
// (QF_BV + QF_LRA + QF_LIRA).
#pragma once

#include "ir.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace formalrnm {

enum class Engine : uint8_t {
    Bmc,        ///< Bounded Model Checking up to `depth` cycles.
    KInduction, ///< Unbounded k-Induction (base case + inductive step up to `depth`).
};

inline const char* toString(Engine e) {
    switch (e) {
        case Engine::Bmc: return "bmc";
        case Engine::KInduction: return "kinduction";
    }
    return "?";
}

struct BmcOptions {
    uint32_t depth = 10;                 ///< Maximum unrolling depth (BMC) or max k (k-Induction).
    std::optional<std::string> property; ///< If set, check only the named assertion.
    bool showMonitors = false;           ///< Include internal monitor signals in traces.
    Engine engine = Engine::Bmc;         ///< Verification engine to run.
    bool enableCoi = true;               ///< Prune signals outside Cone of Influence before solving.
};

enum class CheckStatus : uint8_t {
    Pass,    ///< Bounded: UNSAT up to `depth` (no counterexample within bound).
    Proven,  ///< Unbounded: mathematically proven for ALL cycles (0..infinity) via k-induction.
    Fail,    ///< SAT: counterexample found at `failCycle`.
    Unknown, ///< Solver returned unknown (e.g. timeout or nonlinear real arithmetic).
};

inline const char* toString(CheckStatus s) {
    switch (s) {
        case CheckStatus::Pass: return "PASS";
        case CheckStatus::Proven: return "PROVEN";
        case CheckStatus::Fail: return "FAIL";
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
    std::string bits;     ///< MSB-first binary digits for BitVec (e.g. "1010").
    std::string rational; ///< Exact Z3 rational or decimal text for Real (e.g. "121/50", "2.42").
    double approx = 0.0;  ///< Floating-point approximation for Real (plotting / VCD).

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

    bool isReal() const { return kind == ir::Sort::Kind::Real; }
    bool isBV() const { return kind == ir::Sort::Kind::BitVec; }

    /// Human-readable representation (e.g. "4'b1010" or "2.42").
    std::string str() const {
        if (isReal())
            return rational;
        return std::to_string(bits.size()) + "'b" + bits;
    }

    /// Parses bit-vector value into uint64_t (returns nullopt for Real or width > 64).
    std::optional<uint64_t> asUint64() const {
        if (!isBV() || bits.empty() || bits.size() > 64)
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

/// Signal values for a single cycle in a counterexample trace.
struct TraceCycle {
    uint32_t cycle = 0;
    /// Indexed by `ir::SignalId`.
    std::vector<TraceValue> values;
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
    std::optional<uint32_t> inductionK; ///< Induction depth k when status == Proven.
    std::string detail;

    bool passed() const { return status == CheckStatus::Pass || status == CheckStatus::Proven; }
    bool proven() const { return status == CheckStatus::Proven; }
};

struct BmcReport {
    uint32_t depth = 0;
    Engine engine = Engine::Bmc;
    std::vector<PropertyResult> results;

    bool allPassed() const {
        for (const auto& r : results)
            if (!r.passed())
                return false;
        return true;
    }

    bool allProven() const {
        if (results.empty())
            return true;
        for (const auto& r : results)
            if (!r.proven())
                return false;
        return true;
    }
};

/// Runs verification (BMC or k-Induction, with optional COI pruning) on all
/// (or selected) assertions in `ts`.
BmcReport check(const ir::TransitionSystem& ts, const BmcOptions& options = {});

/// Runs unbounded k-Induction directly (convenience wrapper setting `Engine::KInduction`).
BmcReport proveKInduction(const ir::TransitionSystem& ts, const BmcOptions& options = {});

/// Formats a counterexample as an aligned cycle-by-cycle text table.
std::string formatTrace(const ir::TransitionSystem& ts, const Counterexample& cex,
                        bool includeMonitors = false);

/// Formats a complete verification report (status lines + counterexample traces)
/// consistently across CLI, Tcl, and Python interfaces.
std::string formatReport(const ir::TransitionSystem& ts, const BmcReport& report,
                         bool includeMonitors = false);

} // namespace formalrnm
