// SPDX-License-Identifier: MIT
//
// Polymorphic ModelChecker interface and factory.
#pragma once

#include "ir.hpp"
#include "report.hpp"

#include <memory>

namespace formalrnm {

class ModelChecker {
public:
    virtual ~ModelChecker() = default;

    virtual Engine engineKind() const = 0;
    virtual CheckReport check(const ir::TransitionSystem& ts,
                              const CheckOptions& options) const = 0;

    /// Instantiates the concrete verification engine for `engine`.
    static std::unique_ptr<ModelChecker> create(Engine engine);
};

} // namespace formalrnm
