// SPDX-License-Identifier: MIT
// Internal helpers converting slang values/types into FormalRNM IR primitives.
#pragma once

#include "ir.hpp"

#include <cstdint>
#include <optional>
#include <string>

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
    /// Converts a double into an exact, Z3-parseable decimal string (no scientific notation).
    static std::string doubleToExactRealText(double v);

    static ir::ExprPtr svIntToIr(const slang::SVInt& sv);
    static ir::ExprPtr constantToIr(const slang::ConstantValue& cv);
    static std::optional<ir::Sort> typeToSort(const slang::ast::Type& ty);

    static ir::ExprPtr toBool(const ir::ExprPtr& e);
    static ir::ExprPtr coerceSort(const ir::ExprPtr& e, const ir::Sort& target);
    static ir::ExprPtr defaultZero(const ir::Sort& s);

    /// Replaces bit slice [hi:lo] of `base` (width `totalW`) with `rhs`.
    static ir::ExprPtr replaceSlice(const ir::ExprPtr& base, uint32_t totalW, uint32_t hi,
                                    uint32_t lo, const ir::ExprPtr& rhs);
};

} // namespace formalrnm::frontend
