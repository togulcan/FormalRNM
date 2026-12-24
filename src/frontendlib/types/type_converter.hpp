// SPDX-License-Identifier: MIT
// Internal helpers converting slang values/types into FormalRNM IR primitives.
#pragma once

#include "aggregate_path.hpp"
#include "ir.hpp"

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace slang {
class ConstantValue;
class SVInt;
} // namespace slang
namespace slang::ast {
class Type;
} // namespace slang::ast

namespace formalrnm::frontend {

class TypeConverter {
public:
    struct LeafSpec {
        AggregatePath suffix; ///< Empty for scalars; structured field/index steps for aggregates.
        ir::Sort sort;
        bool fourState = false; ///< Holds X (rather than 0) until it is first assigned.
    };

    static ir::ExprPtr svIntToIr(const slang::SVInt& sv);
    static ir::ExprPtr constantToIr(const slang::ConstantValue& cv);
    static std::optional<ir::Sort> typeToSort(const slang::ast::Type& ty);

    /// Flattens scalars, packed structs/arrays, unpacked structs, and fixed-size unpacked arrays
    /// into leaf signal specs in canonical field / declaration-range order.
    static std::vector<LeafSpec> flattenLeaves(const slang::ast::Type& ty);

    /// True if values of this type have named or indexed leaves.
    static bool isAggregate(const slang::ast::Type& ty);

    /// Flattens a compile-time constant value (scalar, unpacked struct, or fixed-size unpacked
    /// array) into `(suffix, ir::ExprPtr)` leaves matching `flattenLeaves(ty)`.
    static std::vector<std::pair<AggregatePath, ir::ExprPtr>> flattenConstant(
        const slang::ast::Type& ty, const slang::ConstantValue& cv);

    static ir::ExprPtr toBool(const ir::ExprPtr& e);
    static ir::ExprPtr coerceSort(const ir::ExprPtr& e, const ir::Sort& target);
    static ir::ExprPtr defaultZero(const ir::Sort& s);

    /// Replaces bit slice [hi:lo] of `base` (width `totalW`) with `rhs`.
    static ir::ExprPtr replaceSlice(const ir::ExprPtr& base, uint32_t totalW, uint32_t hi,
                                    uint32_t lo, const ir::ExprPtr& rhs);
};

} // namespace formalrnm::frontend
