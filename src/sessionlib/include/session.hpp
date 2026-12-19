// SPDX-License-Identifier: MIT
//
// Stateful verification session & declarative TOML job loader.
//
// Supports staged execution (`read` -> `elaborate` -> configure -> `lower` ->
// `prove` -> `writeVcd`) so that any UI layer (CLI, TOML runner, or future
// Python/Tcl frontends) can elaborate a design once and iteratively configure
// and prove properties.
#pragma once

#include "bmc.hpp"
#include "frontend.hpp"
#include "ir.hpp"
#include "lower.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace formalrnm {

/// Declarative verification job specification (loaded from `.toml` or CLI).
struct JobConfig {
    FrontendOptions frontend;
    BmcOptions bmc;
    std::optional<std::string> vcdPath;
    bool dumpIr = false;
};

/// Parses a declarative TOML job configuration from text.
/// Relative paths in `design.files`, `design.include_dirs`, and `output.vcd`
/// are resolved against `baseDir` when `baseDir` is non-empty.
/// Throws `std::runtime_error` on syntax or schema errors.
JobConfig parseJobToml(std::string_view tomlText, const std::filesystem::path& baseDir = {});

/// Loads a declarative TOML job file from disk, resolving relative paths
/// against the job file's parent directory.
/// Throws `std::runtime_error` on I/O, syntax, or schema errors.
JobConfig loadJobFile(const std::string& path);

/// Stateful verification session orchestrating FormalRNM's pipeline.
class Session {
public:
    enum class State : uint8_t {
        Empty,      ///< Sources staged (or none yet), not elaborated.
        Elaborated, ///< slang elaboration succeeded (`design()` is non-null).
        Lowered,    ///< AST lowered to `ir::TransitionSystem`.
        Proved,     ///< BMC completed (`lastReport()` is non-null).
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

    // --- Stage 3: Lower (AST -> IR) & BMC configuration ---------------------
    /// Lowers the elaborated AST into `ir::TransitionSystem`.
    /// Automatically calls `elaborate()` if not yet elaborated.
    /// Throws `std::runtime_error` on elaboration failure or `LowerError`.
    const ir::TransitionSystem& lower();

    /// BMC / k-Induction configuration tweaks preserve cached elaboration and lowering.
    Session& setDepth(uint32_t depth);
    Session& setEngine(Engine engine);
    Session& setEnableCoi(bool enable);
    Session& selectProperty(std::string propertyName);
    Session& clearPropertySelection();
    Session& setShowMonitors(bool show);

    // --- Stage 4: Prove (Z3 BMC) & Trace export -----------------------------
    /// Runs BMC on the lowered transition system (auto-lowering if needed).
    const BmcReport& prove();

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
