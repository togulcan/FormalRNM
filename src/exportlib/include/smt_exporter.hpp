// SPDX-License-Identifier: MIT
//
// SMT-LIB2, VMT, and CHC-SMT2 (Horn) exporter for FormalRNM's TransitionSystem IR.
//
// Emits standalone solver-independent files using FormalRNM's exact mixed-domain
// BitVec + exact-rational Real semantics:
//   - Smt2 : Unrolled BMC query (`(check-sat)`): SAT = CEX/witness, UNSAT = holds up to depth.
//   - Vmt  : Symbolic transition system (`:next`, `:init`, `:trans`, `:invar-property`)
//            for nuXmv, ic3ia, and other VMT-compatible model checkers.
//   - Chc  : Constrained Horn Clauses (`(set-logic HORN)`) for Z3 Spacer, Golem, Eldarica.
#pragma once

#include "ir.hpp"

#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>

namespace formalrnm {

/// Target export format for `SmtExporter`.
enum class SmtFormat : uint8_t {
    Smt2, ///< Unrolled BMC query in standard SMT-LIB2.
    Vmt,  ///< Symbolic transition system in VMT format (nuXmv / ic3ia).
    Chc,  ///< Constrained Horn Clauses in SMT-LIB2 (`(set-logic HORN)`).
};

const char* toString(SmtFormat fmt);

/// Parses format name: `"smt2"` / `"smtlib2"`, `"vmt"`, `"chc"` / `"horn"`.
/// Throws `std::invalid_argument` on unknown format names.
SmtFormat parseSmtFormat(std::string_view name);

struct SmtExportOptions {
    SmtFormat format = SmtFormat::Smt2;
    uint32_t depth = 10;                 ///< Unrolling depth for `SmtFormat::Smt2` (must be >= 1).
    std::optional<std::string> property; ///< Export only the named assert/cover property.
    const ir::Property* target = nullptr; ///< Export exactly this property; overrides `property`.
    bool enableCoi = true;               ///< Prune signals outside COI before exporting.
    bool includeAssumes = true;          ///< Include `Assume` constraints.
    bool includeCheckSat = true;         ///< Emit `(check-sat)` / `(exit)` for `Smt2` and `Chc`.
    bool includeGetModel = false;        ///< Emit `(get-model)` after `(check-sat)` for `Smt2`.
    std::string logic;                   ///< Override `(set-logic ...)` (empty = auto-detect).
};

/// Exports a `TransitionSystem` to standard SMT-LIB2, VMT, or CHC-SMT2.
class SmtExporter {
public:
    explicit SmtExporter(const ir::TransitionSystem& ts);

    std::string exportString(const SmtExportOptions& options = {}) const;
    void write(std::ostream& os, const SmtExportOptions& options = {}) const;
    void writeFile(const std::string& path, const SmtExportOptions& options = {}) const;

private:
    const ir::TransitionSystem& ts_;
};

/// Convenience free functions matching `writeVcd` / `writeVcdFile`.
std::string exportSmt(const ir::TransitionSystem& ts, const SmtExportOptions& options = {});
void writeSmtFile(const std::string& path, const ir::TransitionSystem& ts,
                  const SmtExportOptions& options = {});

} // namespace formalrnm
