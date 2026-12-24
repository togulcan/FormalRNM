// SPDX-License-Identifier: MIT
//
// Exact decimal text for floating-point constants.
#pragma once

#include <string>

namespace formalrnm::frontend {

/// Converts a double into an exact decimal string without exponent, as solvers read it.
std::string exactRealText(double v);

} // namespace formalrnm::frontend
