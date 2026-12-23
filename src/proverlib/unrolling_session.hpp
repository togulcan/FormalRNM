// SPDX-License-Identifier: MIT
// Shared incremental SMT unrolling session and parallel task runner for proverlib.
#pragma once

#include "cex_extractor.hpp"
#include "coi.hpp"
#include "report.hpp"
#include "z3_encoder.hpp"

#include <z3++.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace formalrnm::prover {

/// Result of a single push/add/check/pop goal query inside an `UnrollingSession`.
struct GoalCheckResult {
    z3::check_result status = z3::unknown;
    std::optional<Counterexample> trace;
    std::string unknownReason;
};

/// Owns a Z3 context, configured `simple_solver`, `Z3TsEncoder`, and
/// `CounterexampleExtractor` for incremental cycle-by-cycle unrolling.
/// Shared by `BmcEngine`, `KInductionEngine`, and `VacuityChecker`.
class UnrollingSession {
public:
    UnrollingSession(const ir::TransitionSystem& ts, uint32_t timeoutMs = 0, uint64_t rlimit = 0,
                     std::string symPrefix = "s");

    /// Unrolls cycle `t` (wire defs, state init/next, optional assumptions, and aux constraints).
    void step(uint32_t t, bool constrainInit, bool includeAssumes = true);

    /// Permits cycles without any input change in event-driven systems. They are skipped by
    /// default, but consistency checks must not mistake "nothing can change" for a conflict.
    void allowIdleCycles() { skipIdleCycles_ = false; }

    /// Checks satisfiability of the accumulated transition + assumption constraints.
    z3::check_result checkConsistent();

    /// Evaluates `goal` under push/pop at cycle `t`, optionally extracting a trace on SAT.
    GoalCheckResult checkGoal(const z3::expr& goal, uint32_t t, bool extractTrace);

    /// Permanently adds `constraint` (and flushes any pending aux constraints).
    void addConstraint(const z3::expr& constraint);

    /// Adds simple-path constraints asserting that the full state vector at cycle `k`
    /// differs from every earlier cycle `0 <= j < k`. No-op if the system is stateless.
    void assertDistinctFromPrevious(uint32_t k);

    bool hasState() const { return !stateIds_.empty(); }
    uint32_t effectiveDepth(uint32_t requestedDepth) const;

    Z3TsEncoder& encoder() { return encoder_; }
    z3::context& ctx() { return ctx_; }

    /// Runs a single-property bounded cover search (shared by BMC and k-Induction).
    static PropertyResult checkCoverProperty(
        const ir::TransitionSystem& origTs, const ir::Property& origProp,
        const CheckOptions& options, std::optional<uint32_t> assumeConflictCycle = std::nullopt);

    /// Resolves `jobs` (`0` = hardware_concurrency, `>= 1` = explicit cap) bounded by `taskCount`.
    static uint32_t resolveWorkerCount(uint32_t jobs, size_t taskCount);

    /// Runs `fn(i)` for `i in [0, taskCount)` using up to `resolveWorkerCount(jobs, taskCount)`
    /// threads, propagating any thrown exception safely to the caller.
    template <typename Fn>
    static void runParallel(size_t taskCount, uint32_t jobs, Fn&& fn) {
        const uint32_t workers = resolveWorkerCount(jobs, taskCount);
        if (workers <= 1) {
            for (size_t i = 0; i < taskCount; ++i)
                fn(i);
            return;
        }

        std::atomic<size_t> nextIdx{0};
        std::mutex errMu;
        std::exception_ptr firstErr;

        std::vector<std::thread> threads;
        threads.reserve(workers);
        for (uint32_t w = 0; w < workers; ++w) {
            threads.emplace_back([&]() {
                while (true) {
                    size_t i = nextIdx.fetch_add(1, std::memory_order_relaxed);
                    if (i >= taskCount)
                        break;
                    try {
                        fn(i);
                    } catch (...) {
                        std::lock_guard<std::mutex> lock(errMu);
                        if (!firstErr)
                            firstErr = std::current_exception();
                        // Stop claiming further tasks on fatal error.
                        nextIdx.store(taskCount, std::memory_order_relaxed);
                        break;
                    }
                }
            });
        }
        for (auto& th : threads)
            th.join();
        if (firstErr)
            std::rethrow_exception(firstErr);
    }

private:
    const ir::TransitionSystem& ts_;
    z3::context ctx_;
    z3::solver solver_;
    Z3TsEncoder encoder_;
    CounterexampleExtractor extractor_;
    bool skipIdleCycles_;
    std::vector<ir::SignalId> stateIds_;
};

/// Resolves a single property inside a COI-pruned transition system (or returns the
/// original transition system / property directly when COI is disabled).
struct ScopedPropertyTarget {
    std::optional<CoiResult> coi;
    const ir::TransitionSystem* ts = nullptr;
    const ir::Property* prop = nullptr;

    ScopedPropertyTarget(const ir::TransitionSystem& origTs, const ir::Property& origProp,
                         bool enableCoi);

    Counterexample maybeLift(Counterexample raw, const ir::TransitionSystem& origTs,
                             uint32_t timeoutMs) const;
};

/// Appends the report warnings that follow from one property result (vacuity, trace lifting).
void appendResultWarnings(const PropertyResult& res, std::vector<std::string>& warnings);

} // namespace formalrnm::prover
