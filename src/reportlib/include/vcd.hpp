// SPDX-License-Identifier: MIT
//
// VCD (Value Change Dump) writer for mixed-signal counterexample traces.
#pragma once

#include "trace.hpp"
#include "transition_system.hpp"

#include <map>
#include <ostream>
#include <string>
#include <vector>

namespace formalrnm {

class VcdWriter {
public:
    explicit VcdWriter(const ir::TransitionSystem& ts, bool includeMonitors = false);

    /// Writes a counterexample trace in IEEE 1364 VCD format (`reg` for BitVec, `real` for Real).
    /// Cycle N starts at time N. If the design has a global clock (`Signal::clockEdge`), cycle N
    /// lasts from 10*N to 10*(N+1) instead and ends with the active clock edge that samples it.
    void write(std::ostream& os, const Counterexample& cex) const;

    /// Writes directly to a file path. Throws on I/O error.
    void writeFile(const std::string& path, const Counterexample& cex) const;

private:
    struct VcdVarEntry {
        ir::SignalId sigId = 0;
        std::string leafName;
        std::string idCode;
        ir::Sort sort;
    };

    struct ScopeNode {
        std::vector<VcdVarEntry> vars;
        std::map<std::string, ScopeNode> children;
    };

    static std::string encodeVcdId(size_t index);
    static void insertIntoScope(ScopeNode& root, const VcdVarEntry& entry,
                                const std::string& fullName);
    static void emitScope(std::ostream& os, const std::string& name, const ScopeNode& node);
    static std::string formatValue(const TraceValue& val, const ir::Sort& sort,
                                   const std::string& idCode);

    const ir::TransitionSystem& ts_;
    bool includeMonitors_;
};

/// Writes a counterexample trace in IEEE 1364 VCD format (`reg` for BitVec, `real` for Real).
void writeVcd(std::ostream& os, const ir::TransitionSystem& ts, const Counterexample& cex,
              bool includeMonitors = false);

/// Convenience overload writing directly to a file path. Throws on I/O error.
void writeVcdFile(const std::string& path, const ir::TransitionSystem& ts,
                  const Counterexample& cex, bool includeMonitors = false);

} // namespace formalrnm
