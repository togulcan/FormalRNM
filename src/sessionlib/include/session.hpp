// SPDX-License-Identifier: MIT
//
// Stateful verification session orchestrating FormalRNM's pipeline.
//
// Supports staged execution (`read` -> `elaborate` -> configure -> `convert` ->
// `prove` -> `writeVcd`) so that any UI layer (CLI, TOML runner, Python, or Tcl)
// can elaborate a design once and iteratively configure and prove properties.
#pragma once

#include "bmc.hpp"
#include "convert.hpp"
#include "frontend.hpp"
#include "ir.hpp"
#include "job_config.hpp"
#include "option_registry.hpp"
#include "smt_exporter.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace formalrnm {

/// Stateful verification session orchestrating FormalRNM's pipeline.
class Session {
public:
    enum class State : uint8_t {
        Empty,      ///< Sources staged (or none yet), not elaborated.
        Elaborated, ///< slang elaboration succeeded (`design()` is non-null).
        Converted,  ///< AST converted to `ir::TransitionSystem`.
        Proved,     ///< Verification completed (`lastReport()` is non-null).
    };

    // --- Stage 1: Read & frontend configuration -----------------------------
    Session& read(std::string file);
    Session& readFiles(std::vector<std::string> files);
    Session& addDefine(std::string define);
    Session& addIncludeDir(std::string dir);
    Session& setParam(std::string name, std::string value);
    Session& clearParams();
    Session& setTop(std::string topModule);
    Session& clearTop();

    /// Applies frontend + conversion + verification configuration from a `JobConfig`.
    /// Resets any previously staged sources/results first.
    Session& applyJob(const JobConfig& job);

    // --- Stage 2: Elaborate (slang, with -DFORMAL) --------------------------
    /// Elaborates staged sources. Returns true on success.
    /// Diagnostics (errors or warnings) are stored in `lastDiagnostics()`.
    bool elaborate();

    // --- Stage 3: Convert (AST -> IR) & engine configuration ----------------
    /// Converts the elaborated AST into `ir::TransitionSystem`.
    /// Automatically calls `elaborate()` if not yet elaborated.
    /// Throws `std::runtime_error` on elaboration failure or `ConvertError`.
    const ir::TransitionSystem& convert();

    /// Conversion options (preserve cached elaboration, invalidate conversion).
    Session& setReset(std::string signal, bool activeLow = true);
    Session& clearReset();
    Session& disableReset();
    Session& setAutoAsyncReset(bool enable);
    Session& setMultiClock(bool enable);
    Session& setMaxLoopIterations(uint32_t limit);
    Session& setMaxInlineDepth(uint32_t depth);

    /// Verification options (preserve cached elaboration and conversion).
    Session& setDepth(uint32_t depth);
    Session& setEngine(Engine engine);
    Session& setEnableCoi(bool enable);
    Session& setCheckVacuity(bool enable);
    Session& setStrictVacuity(bool enable);
    Session& setSimplePath(bool enable);
    Session& setTimeoutMs(uint32_t timeoutMs);
    Session& setRlimit(uint64_t rlimit);
    Session& setJobs(uint32_t jobs);
    Session& selectProperty(std::string propertyName);
    Session& clearPropertySelection();
    Session& setShowTrace(bool show);
    Session& setShowMonitors(bool show);

    /// Unified string-keyed option access backed by `optionSpecs()`.
    Session& setOption(std::string_view name, std::string_view value);
    std::string getOption(std::string_view name) const;

    // --- Stage 4: Prove & Trace export --------------------------------------
    /// Runs the configured verification engine on the converted transition system. The traces
    /// of a design with reals are then replayed in floating point (`Counterexample::floatReplay`).
    const CheckReport& prove();

    /// Checks whether all `Assume` constraints remain jointly satisfiable up to `depth`.
    ConsistencyChecker::Outcome checkAssumptions();

    /// Runs standalone assumption consistency + assertion trigger reachability checking.
    VacuityReport checkVacuity();

    /// Exports VCD for `propertyName` (or the first failing property if omitted).
    /// Returns true if a counterexample existed and was written; false otherwise.
    /// Throws if no report exists yet or on file I/O error.
    bool writeVcd(const std::string& path,
                  const std::optional<std::string>& propertyName = std::nullopt) const;

    /// Export options that follow from the configuration: depth, COI, and selected property.
    SmtExportOptions exportOptions() const;

    /// Exports the converted transition system as an SMT-LIB2, VMT, or CHC string.
    /// Automatically calls `convert()` if not yet converted.
    std::string exportSmt(const SmtExportOptions& options);

    /// Writes the exported SMT-LIB2, VMT, or CHC encoding to `path`.
    void writeSmt(const std::string& path, const SmtExportOptions& options);

    // --- Inspection & lifecycle ---------------------------------------------
    State state() const { return state_; }
    /// The complete configuration.
    const JobConfig& config() const { return config_; }
    const FrontendOptions& frontendOptions() const { return config_.frontend; }
    const ConvertOptions& convertOptions() const { return config_.convert; }
    const CheckOptions& checkOptions() const { return config_.check; }
    const std::string& lastDiagnostics() const { return diagnostics_; }

    const Design* design() const { return design_.get(); }
    Design* design() { return design_.get(); }
    const ir::TransitionSystem* transitionSystem() const { return ts_ ? &*ts_ : nullptr; }
    const CheckReport* lastReport() const { return report_ ? &*report_ : nullptr; }

    /// Clears all staged files, configuration, and cached pipeline artifacts.
    void reset();

private:
    /// The inputs of a stage. Asking for them drops the results that depend on them.
    FrontendOptions& editFrontend();
    ConvertOptions& editConvert();
    CheckOptions& editCheck();

    void ensureConverted();
    /// Replays the traces of the report with floating-point numbers, as a simulator would.
    void replayTraces();
    void invalidateElaboration();
    void invalidateConversion();
    void invalidateProof();

    State state_ = State::Empty;
    JobConfig config_;
    std::string diagnostics_;
    std::unique_ptr<Design> design_;
    std::optional<ir::TransitionSystem> ts_;
    std::optional<CheckReport> report_;
};

} // namespace formalrnm
