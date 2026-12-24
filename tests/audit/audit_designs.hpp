// SPDX-License-Identifier: MIT
//
// The designs that the audits run on.
#pragma once

#include "convert.hpp"
#include "ir.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace formalrnm::audit {

using namespace formalrnm::ir;

/// All examples and regression designs, sorted.
std::vector<std::filesystem::path> collectAllDesigns();

/// Designs below a `multiclock/` directory need multi-clock mode.
ConvertOptions convertOptionsFor(const std::filesystem::path& design);

/// Returns nullptr if there is no such property.
const Property* findPropertyByName(const TransitionSystem& ts, const std::string& name);

} // namespace formalrnm::audit
