// SPDX-License-Identifier: MIT
//
// Selects with an index that is only known at run time: every element that the index may denote
// becomes a choice with its own condition.
#pragma once

#include "env.hpp"
#include "expr_component.hpp"

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace slang::ast {
class Expression;
class RangeSelectExpression;
class Type;
} // namespace slang::ast

namespace formalrnm::frontend {

/// Most elements that an index computed at run time may choose between.
constexpr size_t kMaxDynamicChoices = 1024;

struct IndexChoices {
    std::vector<std::pair<ir::ExprPtr, int32_t>> values; ///< `index == i`, and `i` itself.
    bool exhaustive = false; ///< The index cannot take any other value.
};

struct SliceChoice {
    ir::ExprPtr cond;
    uint32_t hi = 0; ///< Selected bits, clipped to the variable.
    uint32_t lo = 0;
    uint32_t skip = 0; ///< Selected bits below the variable.
};

struct SliceChoices {
    std::vector<SliceChoice> slices;
    bool exhaustive = false;
};

/// The values in [first, last] that `index` can take.
IndexChoices indexChoices(const ir::ExprPtr& index, int64_t first, int64_t last);

/// Width of the elements that a select on a packed value of this type counts in.
uint32_t packedElementWidth(const slang::ast::Type& type);

class DynamicIndex : public ExprComponent {
public:
    using ExprComponent::ExprComponent;

    /// All slices that `x[base +: n]` or `x[base -: n]` may denote.
    SliceChoices sliceChoices(const slang::ast::RangeSelectExpression& sel, const Env& env);
    /// The arbitrary value that a read outside the bounds returns.
    ir::ExprPtr outOfRangeRead(const ir::Sort& sort, const slang::ast::Expression& expr);
};

} // namespace formalrnm::frontend
