// SPDX-License-Identifier: MIT
#include "continuous_assigner.hpp"

#include "convert.hpp"
#include "expr_converter.hpp"
#include "type_converter.hpp"

#include <slang/ast/expressions/AssignmentExpressions.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/AllTypes.h>
#include <slang/ast/types/NetType.h>

#include <utility>

namespace formalrnm::frontend {

namespace ast = slang::ast;

void ContinuousAssigner::convert(const ast::Expression& expr, const std::string& loc) {
    const auto* assignment = expr.as_if<ast::AssignmentExpression>();
    if (!assignment)
        throw ConvertError("expected assignment expression in continuous assign");
    if (TypeConverter::isAggregate(*assignment->left().type))
        assign(assignment->left(), expr_.convertAggregate(assignment->right(), {}), loc);
    else
        assignScalar(assignment->left(), expr_.convert(assignment->right(), {}), loc);
}

void ContinuousAssigner::assign(const ast::Expression& lhs, const LeafValueList& values,
                                const std::string& loc) {
    if (!TypeConverter::isAggregate(*lhs.type)) {
        if (values.size() != 1)
            throw ConvertError("continuous aggregate/scalar assignment shape mismatch");
        assignScalar(lhs, values[0].second, loc);
        return;
    }
    const auto path = expr_.paths().resolve(lhs, {});
    if (path.hasSlice)
        throw ConvertError("unexpected packed slice on aggregate continuous assignment LHS");
    if (TypeConverter::flattenLeaves(*lhs.type).size() != values.size())
        throw ConvertError("continuous aggregate assignment leaf count mismatch");
    addDriver(*path.root, path.unpackedPath, *lhs.type, values, loc);
}

void ContinuousAssigner::assignScalar(const ast::Expression& lhs, const ir::ExprPtr& rhs,
                                      const std::string& loc) {
    for (const auto& [expr, path, value] : expr_.paths().splitTarget(lhs, rhs, {})) {
        if (!path.hasSlice) {
            addDriver(*path.root, path.unpackedPath, *expr->type, {{AggregatePath{}, value}}, loc);
            continue;
        }
        const auto target = ctx_.nets().resolveInOutAlias(path.root, path.unpackedPath);
        const auto id = ctx_.findSignal(target);
        if (!id)
            throw ConvertError("unknown LHS signal: " + std::string(target.root->name) +
                               target.path.str());
        ctx_.drivers().bindWireSlice(*id, path.hi, path.lo, value, loc);
    }
}

void ContinuousAssigner::addDriver(const ast::Symbol& root, const AggregatePath& basePath,
                                   const ast::Type& type, const LeafValueList& values,
                                   const std::string& loc) {
    const EnvKey target = ctx_.nets().resolveInOutAlias(&root, basePath);
    if (target.root->kind == ast::SymbolKind::Net) {
        if (!addArrayDriver(target, type, values, loc))
            ctx_.nets().addDriver(target, type, values);
        return;
    }

    const auto leaves = TypeConverter::flattenLeaves(type);
    if (leaves.size() != values.size())
        throw ConvertError("continuous aggregate assignment leaf count mismatch");
    for (size_t i = 0; i < leaves.size(); ++i) {
        const EnvKey key{target.root, target.path.concat(leaves[i].suffix)};
        const auto id = ctx_.findSignal(key);
        if (!id)
            throw ConvertError("unknown LHS signal: " + std::string(key.root->name) +
                               key.path.str());
        ctx_.drivers().bindWire(*id, values[i].second, loc);
    }
}

bool ContinuousAssigner::addArrayDriver(const EnvKey& target, const ast::Type& type,
                                        const LeafValueList& values, const std::string& loc) {
    const auto& canon = type.getCanonicalType();
    const auto& netType = target.root->as<ast::NetSymbol>().netType.getDataType();
    if (canon.kind != ast::SymbolKind::FixedSizeUnpackedArrayType ||
        canon.isMatching(netType.getCanonicalType()))
        return false; // one net, possibly of an array type
    const auto& array = canon.as<ast::FixedSizeUnpackedArrayType>();
    const auto elemLeaves = TypeConverter::flattenLeaves(array.elementType);
    if (elemLeaves.empty() || values.size() != array.range.width() * elemLeaves.size())
        return false;

    const int32_t step = array.range.isDescending() ? -1 : 1;
    int32_t idx = array.range.left;
    for (size_t offset = 0; offset < values.size(); offset += elemLeaves.size(), idx += step) {
        LeafValueList elemValues;
        elemValues.reserve(elemLeaves.size());
        for (size_t k = 0; k < elemLeaves.size(); ++k)
            elemValues.emplace_back(elemLeaves[k].suffix, values[offset + k].second);
        addDriver(*target.root, target.path.withIndex(idx), array.elementType, elemValues, loc);
    }
    return true;
}

} // namespace formalrnm::frontend
