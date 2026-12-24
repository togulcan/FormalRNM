// SPDX-License-Identifier: MIT
//
// Drivers that are active all the time: `assign`, net initializers, ports, and gates.
#pragma once

#include "ast_converter_base.hpp"

#include <string>

namespace slang::ast {
class Expression;
class Symbol;
class Type;
} // namespace slang::ast

namespace formalrnm::frontend {

class ExprConverter;

class ContinuousAssigner : public AstConverterBase {
public:
    ContinuousAssigner(ConvertContext& ctx, ExprConverter& expr) :
        AstConverterBase(ctx), expr_(expr) {}

    /// The assignment of a continuous assign statement.
    void convert(const slang::ast::Expression& assignment, const std::string& loc);
    void assign(const slang::ast::Expression& lhs, const LeafValueList& values,
                const std::string& loc);
    void assignScalar(const slang::ast::Expression& lhs, const ir::ExprPtr& rhs,
                      const std::string& loc);
    /// Drives a whole net or variable, or a member or element of it.
    void addDriver(const slang::ast::Symbol& root, const AggregatePath& basePath,
                   const slang::ast::Type& type, const LeafValueList& values,
                   const std::string& loc);

private:
    /// Splits a driver of a whole array of nets, since each net is resolved independently.
    /// Returns false if the target is no array of nets.
    bool addArrayDriver(const EnvKey& target, const slang::ast::Type& type,
                        const LeafValueList& values, const std::string& loc);

    ExprConverter& expr_;
};

} // namespace formalrnm::frontend
