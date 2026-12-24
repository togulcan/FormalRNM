// SPDX-License-Identifier: MIT
// Structured aggregate path representation (struct field / unpacked array index steps)
// used as canonical leaf identity inside frontendlib (never fragile concatenated strings).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace formalrnm::frontend {

struct PathStep {
    enum class Kind : uint8_t { Field, Index };

    Kind kind = Kind::Field;
    std::string field;
    int32_t index = 0;

    static PathStep makeField(std::string name) {
        return PathStep{.kind = Kind::Field, .field = std::move(name), .index = 0};
    }

    static PathStep makeIndex(int32_t idx) {
        return PathStep{.kind = Kind::Index, .field = {}, .index = idx};
    }

    bool operator==(const PathStep&) const = default;
};

struct AggregatePath {
    std::vector<PathStep> steps;

    bool empty() const { return steps.empty(); }
    size_t size() const { return steps.size(); }

    void pushField(std::string name) { steps.push_back(PathStep::makeField(std::move(name))); }
    void pushIndex(int32_t idx) { steps.push_back(PathStep::makeIndex(idx)); }

    AggregatePath withField(std::string name) const {
        AggregatePath out = *this;
        out.pushField(std::move(name));
        return out;
    }

    AggregatePath withIndex(int32_t idx) const {
        AggregatePath out = *this;
        out.pushIndex(idx);
        return out;
    }

    AggregatePath concat(const AggregatePath& suffix) const {
        if (steps.empty())
            return suffix;
        if (suffix.steps.empty())
            return *this;
        AggregatePath out = *this;
        out.steps.insert(out.steps.end(), suffix.steps.begin(), suffix.steps.end());
        return out;
    }

    AggregatePath tail() const {
        AggregatePath out;
        if (steps.size() > 1)
            out.steps.assign(steps.begin() + 1, steps.end());
        return out;
    }

    /// Formats the path in hierarchical SystemVerilog notation (e.g. ".V", "[0].V").
    std::string str() const {
        std::string out;
        for (const auto& s : steps) {
            if (s.kind == PathStep::Kind::Field) {
                out.push_back('.');
                out += s.field;
            } else {
                out.push_back('[');
                out += std::to_string(s.index);
                out.push_back(']');
            }
        }
        return out;
    }

    bool operator==(const AggregatePath&) const = default;
};

struct AggregatePathHash {
    size_t operator()(const AggregatePath& p) const noexcept {
        size_t h = p.steps.size();
        for (const auto& s : p.steps) {
            size_t sh = std::hash<uint8_t>{}(static_cast<uint8_t>(s.kind));
            if (s.kind == PathStep::Kind::Field) {
                sh ^= std::hash<std::string>{}(s.field) + 0x9e3779b97f4a7c15ULL + (sh << 6) +
                      (sh >> 2);
            } else {
                sh ^= std::hash<int32_t>{}(s.index) + 0x9e3779b97f4a7c15ULL + (sh << 6) + (sh >> 2);
            }
            h ^= sh + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        }
        return h;
    }
};

} // namespace formalrnm::frontend
