// SPDX-License-Identifier: MIT
#include "path_resolver.hpp"

#include "convert.hpp"
#include "expr_converter.hpp"
#include "type_converter.hpp"

#include <slang/ast/expressions/AssignmentExpressions.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/expressions/OperatorExpressions.h>
#include <slang/ast/expressions/SelectExpressions.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/AllTypes.h>
#include <slang/ast/types/Type.h>

#include <algorithm>
#include <iterator>
#include <string>

namespace formalrnm::frontend {

namespace ast = slang::ast;

namespace {

bool isUnpackedArray(const ast::Type& canon) {
    return canon.kind == ast::SymbolKind::FixedSizeUnpackedArrayType;
}

/// Collects targets, up to a limit that keeps the generated logic at a reasonable size.
class TargetList {
public:
    void add(DynamicTarget target) {
        if (list_.size() >= kMaxDynamicChoices)
            throw ConvertError("assignment target selects among too many elements");
        list_.push_back(std::move(target));
    }
    std::vector<DynamicTarget> take() { return std::move(list_); }

private:
    std::vector<DynamicTarget> list_;
};

} // namespace

void ResolvedPath::narrow(uint32_t offset, uint32_t width) {
    lo = (hasSlice ? lo : 0) + offset;
    hi = lo + width - 1;
    hasSlice = true;
}

std::pair<uint32_t, uint32_t> PathResolver::evalRangeBounds(const ast::RangeSelectExpression& sel,
                                                            const Env& env) {
    auto lOpt = expr_.evalConstInt(sel.left(), env);
    auto rOpt = expr_.evalConstInt(sel.right(), env);
    if (!lOpt || !rOpt)
        throw ConvertError("non-constant range-select bounds are not supported");
    return ConvertContext::evalRangeBounds(sel, *lOpt, *rOpt);
}

std::optional<ResolvedPath> PathResolver::tryResolve(const ast::Expression& expr, const Env& env) {
    switch (expr.kind) {
        case ast::ExpressionKind::NamedValue:
        case ast::ExpressionKind::HierarchicalValue: {
            const auto& symbol = expr.as<ast::ValueExpressionBase>().symbol;
            if (symbol.kind == ast::SymbolKind::Parameter ||
                symbol.kind == ast::SymbolKind::EnumValue || symbol.kind == ast::SymbolKind::Genvar)
                return std::nullopt;
            return ResolvedPath{.root = &symbol};
        }
        case ast::ExpressionKind::MemberAccess:
            return resolveMember(expr.as<ast::MemberAccessExpression>(), env);
        case ast::ExpressionKind::ElementSelect:
            return resolveElement(expr.as<ast::ElementSelectExpression>(), env);
        case ast::ExpressionKind::RangeSelect:
            return resolveRange(expr.as<ast::RangeSelectExpression>(), env);
        default: return std::nullopt;
    }
}

std::optional<ResolvedPath> PathResolver::resolveMember(const ast::MemberAccessExpression& mem,
                                                        const Env& env) {
    auto path = tryResolve(mem.value(), env);
    if (!path)
        return std::nullopt;
    const auto& canon = mem.value().type->getCanonicalType();
    if (canon.kind == ast::SymbolKind::UnpackedStructType) {
        path->unpackedPath.pushField(std::string(mem.member.name));
        return path;
    }
    if (canon.kind == ast::SymbolKind::PackedStructType) {
        const auto& field = mem.member.as<ast::FieldSymbol>();
        path->narrow(static_cast<uint32_t>(field.bitOffset),
                     static_cast<uint32_t>(field.getType().getBitWidth()));
        return path;
    }
    return std::nullopt;
}

std::optional<ResolvedPath> PathResolver::resolveElement(const ast::ElementSelectExpression& sel,
                                                         const Env& env) {
    auto path = tryResolve(sel.value(), env);
    if (!path)
        return std::nullopt;
    const auto idx = expr_.evalConstInt(sel.selector(), env);
    if (!idx)
        return std::nullopt;
    const auto index = static_cast<int32_t>(*idx);
    const auto& canon = sel.value().type->getCanonicalType();
    if (isUnpackedArray(canon)) {
        if (!canon.as<ast::FixedSizeUnpackedArrayType>().range.containsPoint(index))
            throw ConvertError("unpacked array index out of bounds");
        path->unpackedPath.pushIndex(index);
        return path;
    }
    if (canon.kind == ast::SymbolKind::DynamicArrayType) {
        const auto size = ctx_.findDynamicArraySize(path->root);
        if (!size)
            throw ConvertError("dynamic array has unknown size in FormalRNM subset");
        if (*idx < 0 || static_cast<uint64_t>(*idx) >= *size)
            throw ConvertError("dynamic array index out of bounds");
        path->unpackedPath.pushIndex(index);
        return path;
    }
    const auto range = sel.value().type->getFixedRange();
    if (!range.containsPoint(index))
        throw ConvertError("packed element-select index out of bounds");
    const uint32_t width = static_cast<uint32_t>(sel.type->getBitWidth());
    path->narrow(static_cast<uint32_t>(range.translateIndex(index)) * width, width);
    return path;
}

std::optional<ResolvedPath> PathResolver::resolveRange(const ast::RangeSelectExpression& sel,
                                                       const Env& env) {
    auto path = tryResolve(sel.value(), env);
    if (!path || !expr_.evalConstInt(sel.left(), env))
        return std::nullopt;
    const auto [hi, lo] = evalRangeBounds(sel, env);
    const uint32_t width = packedElementWidth(*sel.value().type);
    path->narrow(lo * width, (hi - lo + 1) * width);
    return path;
}

ResolvedPath PathResolver::resolve(const ast::Expression& expr, const Env& env) {
    if (auto rp = tryResolve(expr, env))
        return *rp;
    const std::string loc = ctx_.locString(expr.sourceRange.start());
    throw ConvertError("unsupported assignment target" + atLocation(loc) +
                       ": expected a variable, member, constant select, or concatenation of these");
}

std::vector<TargetPart> PathResolver::splitTarget(const ast::Expression& lhs,
                                                  const ir::ExprPtr& rhs, const Env& env) {
    if (lhs.kind != ast::ExpressionKind::Concatenation)
        return {{&lhs, resolve(lhs, env), rhs}};

    std::vector<const ast::Expression*> flat; // most significant first
    auto flatten = [&](auto& self, const ast::Expression& e) -> void {
        if (e.kind == ast::ExpressionKind::Concatenation) {
            for (const auto* op : e.as<ast::ConcatenationExpression>().operands())
                self(self, *op);
        } else {
            flat.push_back(&e);
        }
    };
    flatten(flatten, lhs);

    uint32_t lo = static_cast<uint32_t>(lhs.type->getBitWidth());
    const ir::ExprPtr value = TypeConverter::coerceSort(rhs, ir::Sort::bv(lo));
    std::vector<TargetPart> parts;
    parts.reserve(flat.size());
    for (const auto* e : flat) {
        const uint32_t width = static_cast<uint32_t>(e->type->getBitWidth());
        lo -= width;
        TargetPart part{e, resolve(*e, env), ir::mkExtract(value, lo + width - 1, lo)};
        for (const auto& other : parts) {
            const auto& p = part.path;
            const auto& q = other.path;
            if (p.root == q.root && p.unpackedPath == q.unpackedPath &&
                (!p.hasSlice || !q.hasSlice || (p.lo <= q.hi && q.lo <= p.hi))) {
                const std::string loc = ctx_.locString(lhs.sourceRange.start());
                throw ConvertError("concatenation target" + atLocation(loc) +
                                   " assigns '" + std::string(p.root->name) +
                                   p.unpackedPath.str() +
                                   "' more than once; the result depends on evaluation order");
            }
        }
        parts.push_back(std::move(part));
    }
    return parts;
}

std::vector<DynamicTarget> PathResolver::dynamicTargets(const ast::Expression& expr,
                                                        const Env& env) {
    if (auto path = tryResolve(expr, env))
        return {{ir::mkTrue(), *path, 0}};
    switch (expr.kind) {
        case ast::ExpressionKind::MemberAccess:
            return memberTargets(expr.as<ast::MemberAccessExpression>(), env);
        case ast::ExpressionKind::ElementSelect: {
            const auto& sel = expr.as<ast::ElementSelectExpression>();
            const auto& canon = sel.value().type->getCanonicalType();
            if (isUnpackedArray(canon) || canon.isIntegral())
                return elementTargets(sel, env);
            break;
        }
        case ast::ExpressionKind::RangeSelect:
            return rangeTargets(expr.as<ast::RangeSelectExpression>(), env);
        default: break;
    }
    resolve(expr, env); // reports why this is not a supported target
    return {};
}

std::vector<DynamicTarget> PathResolver::memberTargets(const ast::MemberAccessExpression& mem,
                                                       const Env& env) {
    const bool packed =
        mem.value().type->getCanonicalType().kind == ast::SymbolKind::PackedStructType;
    auto targets = dynamicTargets(mem.value(), env);
    for (auto& t : targets) {
        if (packed) {
            const auto& field = mem.member.as<ast::FieldSymbol>();
            t.path.narrow(static_cast<uint32_t>(field.bitOffset),
                          static_cast<uint32_t>(field.getType().getBitWidth()));
        } else {
            t.path.unpackedPath.pushField(std::string(mem.member.name));
        }
    }
    return targets;
}

std::vector<DynamicTarget> PathResolver::elementTargets(const ast::ElementSelectExpression& sel,
                                                        const Env& env) {
    const auto& canon = sel.value().type->getCanonicalType();
    const bool unpacked = isUnpackedArray(canon);
    const auto range = unpacked ? canon.as<ast::FixedSizeUnpackedArrayType>().range
                                : sel.value().type->getFixedRange();
    const uint32_t width = unpacked ? 0 : static_cast<uint32_t>(sel.type->getBitWidth());
    const auto choices =
        indexChoices(expr_.convert(sel.selector(), env), range.lower(), range.upper());
    TargetList out;
    for (const auto& base : dynamicTargets(sel.value(), env)) {
        for (const auto& [cond, i] : choices.values) {
            DynamicTarget t = base;
            if (unpacked)
                t.path.unpackedPath.pushIndex(i);
            else
                t.path.narrow(static_cast<uint32_t>(range.translateIndex(i)) * width, width);
            t.cond = ir::mkAnd(base.cond, cond);
            out.add(std::move(t));
        }
    }
    return out.take();
}

std::vector<DynamicTarget> PathResolver::rangeTargets(const ast::RangeSelectExpression& sel,
                                                      const Env& env) {
    const auto bases = dynamicTargets(sel.value(), env);
    SliceChoices choices;
    if (expr_.evalConstInt(sel.left(), env)) {
        const auto [hi, lo] = evalRangeBounds(sel, env);
        const uint32_t w = packedElementWidth(*sel.value().type);
        choices.slices.push_back({ir::mkTrue(), (hi + 1) * w - 1, lo * w, 0});
    } else {
        choices = dynamicIndex_.sliceChoices(sel, env);
    }
    TargetList out;
    for (const auto& base : bases) {
        for (const auto& c : choices.slices) {
            DynamicTarget t = base;
            t.path.narrow(c.lo, c.hi - c.lo + 1);
            t.cond = ir::mkAnd(base.cond, c.cond);
            t.skip = c.skip;
            out.add(std::move(t));
        }
    }
    return out.take();
}

} // namespace formalrnm::frontend
