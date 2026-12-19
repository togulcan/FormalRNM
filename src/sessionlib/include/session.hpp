// SPDX-License-Identifier: MIT
//
// Stateful verification session orchestrating FormalRNM's pipeline.
//
// Supports staged execution (`read` -> `elaborate` -> configure -> `convert` ->
// `prove` -> `writeVcd`) so that any UI layer (CLI, TOML runner, Python, or Tcl)
// can elaborate a design once and iteratively configure and prove properties.
#pragma once

#include "bmc.hpp"
#include "frontend.hpp"
#include "ir.hpp"
#include "job_config.hpp"
#include "convert.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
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

    /// Applies frontend + BMC configuration from a `JobConfig`.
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

    /// BMC / k-Induction configuration tweaks preserve cached elaboration and conversion.
    Session& setDepth(uint32_t depth);
    Session& setEngine(Engine engine);
    Session& setEnableCoi(bool enable);
    Session& setCheckVacuity(bool enable);
    Session& setStrictVacuity(bool enable);
    Session& selectProperty(std::string propertyName);
    Session& clearPropertySelection();
    Session& setShowMonitors(bool show);

    // --- Stage 4: Prove & Trace export --------------------------------------
    /// Runs the configured verification engine on the converted transition system.
    const BmcReport& prove();

    /// Checks whether all `Assume` constraints remain jointly satisfiable up to `depth`.
    /// Returns the earliest conflicting cycle, or `std::nullopt` if consistent.
    std::optional<uint32_t> checkAssumptions();

    /// Runs standalone assumption consistency + assertion trigger reachability checking.
    VacuityReport checkVacuity();

    /// Exports VCD for `propertyName` (or the first failing property if omitted).
    /// Returns true if a counterexample existed and was written; false otherwise.
    /// Throws if no report exists yet or on file I/O error.
    bool writeVcd(const std::string& path,
                  const std::optional<std::string>& propertyName = std::nullopt) const;

    // --- Inspection & lifecycle ---------------------------------------------
    State state() const { return state_; }
    const FrontendOptions& frontendOptions() const { return frontend_; }
    const BmcOptions& bmcOptions() const { return bmc_; }
    const std::string& lastDiagnostics() const { return diagnostics_; }

    const Design* design() const { return design_.get(); }
    Design* design() { return design_.get(); }
    const ir::TransitionSystem* transitionSystem() const { return ts_ ? &*ts_ : nullptr; }
    const BmcReport* lastReport() const { return report_ ? &*report_ : nullptr; }

    /// Clears all staged files, configuration, and cached pipeline artifacts.
    void reset();

private:
    void invalidateElaboration();
    void invalidateProof();

    State state_ = State::Empty;
    FrontendOptions frontend_;
    BmcOptions bmc_;
    std::string diagnostics_;
    std::unique_ptr<Design> design_;
    std::optional<ir::TransitionSystem> ts_;
    std::optional<BmcReport> report_;
};

} // namespace formalrnm
