// SPDX-License-Identifier: MIT
//
// Matching a value against the items of `case`, `inside`, and `==?`.
#pragma once

#include "env.hpp"
#include "expr_component.hpp"

#include <cstdint>

namespace slang::ast {
class Expression;
class ValueRangeExpression;
} // namespace slang::ast

namespace formalrnm::frontend {

/// Which X and Z bits of an item match anything.
enum class WildcardMode : uint8_t {
    None,  ///< Plain equality; X/Z bits in the item are rejected.
    ZOnly, ///< `casez`: Z/? bits in the item are don't-care.
    XAndZ, ///< `casex`, `case inside`, `==?`: X and Z bits in the item are don't-care.
};

class ItemMatcher : public ExprComponent {
public:
    using ExprComponent::ExprComponent;

    /// Builds the 1-bit condition that `value` matches `item` (a scalar expression or, for
    /// `inside`, a `[lo:hi]` range) under the given wildcard rule.
    ir::ExprPtr match(const ir::ExprPtr& value, const slang::ast::Expression& item,
                      WildcardMode mode, const Env& env);

private:
    ir::ExprPtr matchRange(const ir::ExprPtr& value, const slang::ast::ValueRangeExpression& range,
                           const Env& env);
};

} // namespace formalrnm::frontend
