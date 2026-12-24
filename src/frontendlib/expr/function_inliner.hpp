// SPDX-License-Identifier: MIT
//
// What the expression converter needs in order to call user-defined functions.
#pragma once

#include "net_drivers.hpp"

#include <vector>

namespace slang::ast {
class SubroutineSymbol;
} // namespace slang::ast

namespace formalrnm::frontend {

/// Function bodies consist of statements, which are converted by code that itself depends on the
/// expression converter. This interface keeps the dependency one-directional.
class FunctionInliner {
public:
    virtual ~FunctionInliner() = default;

    /// Inlines a function call in an expression. The body sees the caller's current values of
    /// module variables (`callerEnv`) but may not assign them.
    virtual LeafValueList inlineCall(const slang::ast::SubroutineSymbol& sub,
                                     const std::vector<LeafValueList>& argValues,
                                     const Env& callerEnv) = 0;
};

} // namespace formalrnm::frontend
