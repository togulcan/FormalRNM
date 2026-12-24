// SPDX-License-Identifier: MIT
//
// The verification engines, by name.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace formalrnm {

enum class Engine : uint8_t {
    Bmc,        ///< Bounded Model Checking up to `depth` cycles.
    KInduction, ///< Unbounded k-Induction (base case + inductive step up to `depth`).
    Spacer,     ///< BMC up to `depth`, then unbounded invariant search with Z3's Spacer (IC3/PDR).
};

inline const char* toString(Engine e) {
    switch (e) {
        case Engine::Bmc: return "bmc";
        case Engine::KInduction: return "kinduction";
        case Engine::Spacer: return "spacer";
    }
    return "?";
}

/// Engine names for error messages.
inline constexpr std::string_view kEngineNames = "'bmc', 'kinduction', or 'spacer'";

inline std::optional<Engine> engineFromString(std::string_view s) {
    if (s == "bmc")
        return Engine::Bmc;
    if (s == "kinduction" || s == "k-induction" || s == "ind")
        return Engine::KInduction;
    if (s == "spacer")
        return Engine::Spacer;
    return std::nullopt;
}

} // namespace formalrnm
