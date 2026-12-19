// SPDX-License-Identifier: MIT
#include "vcd.hpp"

#include <cstdio>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace formalrnm {

namespace {

/// Encodes a 0-based index into a printable IEEE 1364 VCD identifier ('!'..'~').
std::string vcdId(size_t index) {
    constexpr size_t kBase = 94; // ASCII 33 ('!') .. 126 ('~')
    std::string id;
    do {
        id.push_back(static_cast<char>('!' + (index % kBase)));
        index /= kBase;
    } while (index > 0);
    return id;
}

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

void insertIntoScope(ScopeNode& root, const VcdVarEntry& entry, const std::string& fullName) {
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

void emitScope(std::ostream& os, const std::string& name, const ScopeNode& node) {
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

std::string formatVcdValue(const TraceValue& val, const ir::Sort& sort, const std::string& idCode) {
    if (sort.isReal() || val.isReal()) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.16g", val.approx);
        return std::string("r") + buf + " " + idCode;
    }
    if (sort.width == 1 && val.bits.size() == 1) {
        return val.bits + idCode;
    }
    std::string bits = val.bits.empty() ? std::string(sort.width, 'x') : val.bits;
    return "b" + bits + " " + idCode;
}

} // namespace

void writeVcd(std::ostream& os, const ir::TransitionSystem& ts, const Counterexample& cex,
              bool includeMonitors) {
    os << "$version FormalRNM $end\n";
    os << "$timescale 1ns $end\n";

    ScopeNode root;
    std::vector<VcdVarEntry> active;
    active.reserve(ts.signals.size());

    for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
        const auto& sig = ts.signals[id];
        if (!includeMonitors && sig.isMonitor)
            continue;
        VcdVarEntry entry;
        entry.sigId = id;
        entry.idCode = vcdId(active.size());
        entry.sort = sig.sort;
        insertIntoScope(root, entry, sig.name);
        active.push_back(std::move(entry));
    }

    const std::string topName = ts.top.empty() ? "top" : ts.top;
    emitScope(os, topName, root);
    os << "$enddefinitions $end\n";

    std::vector<std::string> prevFormatted(active.size());
    for (size_t ci = 0; ci < cex.cycles.size(); ++ci) {
        const auto& row = cex.cycles[ci];
        os << '#' << row.cycle << '\n';
        for (size_t i = 0; i < active.size(); ++i) {
            const auto& v = active[i];
            if (v.sigId >= row.values.size())
                continue;
            std::string formatted = formatVcdValue(row.values[v.sigId], v.sort, v.idCode);
            if (ci == 0 || formatted != prevFormatted[i]) {
                os << formatted << '\n';
                prevFormatted[i] = std::move(formatted);
            }
        }
    }
}

void writeVcdFile(const std::string& path, const ir::TransitionSystem& ts,
                  const Counterexample& cex, bool includeMonitors) {
    std::ofstream os(path);
    if (!os)
        throw std::runtime_error("unable to open VCD file for writing: " + path);
    writeVcd(os, ts, cex, includeMonitors);
    os.flush();
    if (!os)
        throw std::runtime_error("error writing VCD file: " + path);
}

} // namespace formalrnm
