// SPDX-License-Identifier: MIT
//
// Options of a verification run.
#pragma once

#include "engine.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace formalrnm {

struct CheckOptions {
    uint32_t depth = 10;                 ///< Maximum unrolling depth (BMC) or max k (k-Induction).
    std::optional<std::string> property; ///< If set, check only the named assert/cover property.
    bool showTrace = false;              ///< Print traces as tables in the report.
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

} // namespace formalrnm
