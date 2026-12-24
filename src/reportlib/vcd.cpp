// SPDX-License-Identifier: MIT
#include "vcd.hpp"

#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace formalrnm {

namespace {
constexpr uint64_t kClockPeriod = 10;
} // namespace

VcdWriter::VcdWriter(const ir::TransitionSystem& ts, bool includeMonitors) :
    ts_(ts), includeMonitors_(includeMonitors) {}

std::string VcdWriter::encodeVcdId(size_t index) {
    constexpr size_t kBase = 94; // ASCII 33 ('!') .. 126 ('~')
    std::string id;
    do {
        id.push_back(static_cast<char>('!' + (index % kBase)));
        index /= kBase;
    } while (index > 0);
    return id;
}

void VcdWriter::insertIntoScope(ScopeNode& root, const VcdVarEntry& entry,
                                const std::string& fullName) {
    ScopeNode* cur = &root;
    size_t start = 0;
    while (true) {
        size_t dot = fullName.find('.', start);
        if (dot == std::string::npos) {
            VcdVarEntry leaf = entry;
            leaf.leafName = fullName.substr(start);
            cur->vars.push_back(std::move(leaf));
            return;
        }
        std::string sub = fullName.substr(start, dot - start);
        cur = &cur->children[sub];
        start = dot + 1;
    }
}

void VcdWriter::emitScope(std::ostream& os, const std::string& name, const ScopeNode& node) {
    os << "$scope module " << name << " $end\n";
    for (const auto& v : node.vars) {
        if (v.sort.isReal()) {
            os << "$var real 64 " << v.idCode << ' ' << v.leafName << " $end\n";
        } else {
            os << "$var reg " << v.sort.width << ' ' << v.idCode << ' ' << v.leafName << " $end\n";
        }
    }
    for (const auto& [childName, child] : node.children)
        emitScope(os, childName, child);
    os << "$upscope $end\n";
}

std::string VcdWriter::formatValue(const TraceValue& val, const ir::Sort& sort,
                                   const std::string& idCode) {
    if (val.isUnknown()) {
        if (sort.isReal() || val.isReal())
            return {}; // IEEE 1364 VCD has no unknown literal for real; omit rather than lie.
        if (sort.width == 1)
            return "x" + idCode;
        return "b" + std::string(sort.width, 'x') + " " + idCode;
    }
    if (sort.isReal() || val.isReal()) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.16g", val.approx);
        return std::string("r") + buf + " " + idCode;
    }
    if (sort.width == 1 && val.bits.size() == 1)
        return val.bits + idCode;
    std::string bits = val.bits.empty() ? std::string(sort.width, 'x') : val.bits;
    return "b" + bits + " " + idCode;
}

void VcdWriter::write(std::ostream& os, const Counterexample& cex) const {
    os << "$version FormalRNM $end\n";
    os << "$timescale 1ns $end\n";
    if (cex.hasUnknownSignals) {
        os << "$comment "
           << (cex.warning.empty()
                   ? "Some COI-pruned signals could not be reconstructed and are marked unknown"
                   : cex.warning)
           << " $end\n";
    }

    ScopeNode root;
    std::vector<VcdVarEntry> active;
    std::vector<std::string> clockIds;
    char edgeLevel = '1'; // clock level after its active edge
    active.reserve(ts_.signals.size());

    for (ir::SignalId id = 0; id < ts_.signals.size(); ++id) {
        const auto& sig = ts_.signals[id];
        if (!includeMonitors_ && sig.isMonitor)
            continue;
        VcdVarEntry entry;
        entry.sigId = id;
        entry.idCode = encodeVcdId(active.size());
        entry.sort = sig.sort;
        insertIntoScope(root, entry, sig.name);
        if (sig.clockEdge != ir::ClockEdge::None) {
            clockIds.push_back(entry.idCode);
            edgeLevel = sig.clockEdge == ir::ClockEdge::Pos ? '1' : '0';
        }
        active.push_back(std::move(entry));
    }

    const std::string topName = ts_.top.empty() ? "top" : ts_.top;
    emitScope(os, topName, root);
    if (!clockIds.empty()) {
        os << "$comment Cycle N lasts from " << kClockPeriod << "*N to " << kClockPeriod
           << "*(N+1) ns; the clock edge at its end samples its values $end\n";
    }
    os << "$enddefinitions $end\n";

    const uint64_t cycleLength = clockIds.empty() ? 1 : kClockPeriod;
    auto setClocks = [&](bool afterEdge) {
        for (const auto& id : clockIds)
            os << (afterEdge ? edgeLevel : (edgeLevel == '1' ? '0' : '1')) << id << '\n';
    };

    std::vector<std::string> prevFormatted(active.size());
    for (size_t ci = 0; ci < cex.cycles.size(); ++ci) {
        const auto& row = cex.cycles[ci];
        const uint64_t start = row.cycle * cycleLength;
        os << '#' << start << '\n';
        setClocks(/*afterEdge=*/ci > 0);
        for (size_t i = 0; i < active.size(); ++i) {
            const auto& v = active[i];
            if (v.sigId >= row.values.size() ||
                ts_.signals[v.sigId].clockEdge != ir::ClockEdge::None)
                continue;
            std::string formatted = formatValue(row.values[v.sigId], v.sort, v.idCode);
            if (formatted.empty())
                continue;
            if (ci == 0 || formatted != prevFormatted[i]) {
                os << formatted << '\n';
                prevFormatted[i] = std::move(formatted);
            }
        }
        if (!clockIds.empty() && ci > 0) {
            os << '#' << start + cycleLength / 2 << '\n';
            setClocks(/*afterEdge=*/false);
        }
    }
    if (!clockIds.empty() && !cex.cycles.empty()) {
        os << '#' << (cex.cycles.back().cycle + uint64_t{1}) * cycleLength << '\n';
        setClocks(/*afterEdge=*/true);
    }
}

void VcdWriter::writeFile(const std::string& path, const Counterexample& cex) const {
    std::ofstream os(path);
    if (!os)
        throw std::runtime_error("unable to open VCD file for writing: " + path);
    write(os, cex);
    os.flush();
    if (!os)
        throw std::runtime_error("error writing VCD file: " + path);
}

void writeVcd(std::ostream& os, const ir::TransitionSystem& ts, const Counterexample& cex,
              bool includeMonitors) {
    VcdWriter(ts, includeMonitors).write(os, cex);
}

void writeVcdFile(const std::string& path, const ir::TransitionSystem& ts,
                  const Counterexample& cex, bool includeMonitors) {
    VcdWriter(ts, includeMonitors).writeFile(path, cex);
}

} // namespace formalrnm
