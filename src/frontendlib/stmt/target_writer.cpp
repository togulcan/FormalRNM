// SPDX-License-Identifier: MIT
#include "target_writer.hpp"

#include "convert.hpp"
#include "expr_converter.hpp"
#include "type_converter.hpp"

#include <slang/ast/expressions/AssignmentExpressions.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/expressions/OperatorExpressions.h>
#include <slang/ast/types/Type.h>

#include <iterator>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace formalrnm::frontend {

namespace ast = slang::ast;

void TargetWriter::write(const ast::Expression& lhs, const ir::ExprPtr& rhs, Env& blockingEnv,
                         Env& targetEnv) {
    if (lhs.kind != ast::ExpressionKind::Concatenation &&
        !expr_.paths().tryResolve(lhs, blockingEnv)) {
        writeDynamic(lhs, {{AggregatePath{}, rhs}}, blockingEnv, targetEnv);
        return;
    }
    for (const auto& part : expr_.paths().splitTarget(lhs, rhs, blockingEnv))
        writePart(part, blockingEnv, targetEnv);
}

ir::ExprPtr TargetWriter::currentValue(const EnvKey& key, const Env& blockingEnv,
                                       const Env& targetEnv) {
    if (const auto it = targetEnv.find(key); it != targetEnv.end())
        return it->second;
    if (!blockingEnv.contains(key)) {
        if (const auto id = ctx_.findSignal(key))
            process_.heldSignals.insert(*id);
    }
    return ctx_.readSymbol(*key.root, blockingEnv, key.path);
}

void TargetWriter::writePart(const TargetPart& part, Env& blockingEnv, Env& targetEnv) {
    const auto& path = part.path;
    const EnvKey key = path.key();
    checkWrite(key, targetEnv);
    if (path.hasSlice) {
        const ir::ExprPtr cur = currentValue(key, blockingEnv, targetEnv);
        targetEnv[key] =
            TypeConverter::replaceSlice(cur, cur->sort.width, path.hi, path.lo, part.value);
        return;
    }
    const auto sort = TypeConverter::typeToSort(*part.expr->type);
    if (!sort)
        throw ConvertError("unsupported LHS variable type: " + std::string(path.root->name) +
                           path.unpackedPath.str());
    targetEnv[key] = TypeConverter::coerceSort(part.value, *sort);
}

void TargetWriter::writeAggregate(const ast::Expression& lhs, const LeafValueList& values,
                                  Env& blockingEnv, Env& targetEnv) {
    const auto leaves = TypeConverter::flattenLeaves(*lhs.type);
    if (leaves.size() == 1 && leaves[0].suffix.empty()) {
        if (values.size() != 1)
            throw ConvertError("aggregate/scalar assignment shape mismatch");
        write(lhs, values[0].second, blockingEnv, targetEnv);
        return;
    }
    if (leaves.size() != values.size())
        throw ConvertError("aggregate assignment leaf count mismatch");
    const auto path = expr_.paths().tryResolve(lhs, blockingEnv);
    if (!path) {
        writeDynamic(lhs, values, blockingEnv, targetEnv);
        return;
    }
    if (path->hasSlice)
        throw ConvertError("unexpected packed slice on aggregate assignment LHS");
    for (size_t i = 0; i < leaves.size(); ++i) {
        const EnvKey key{path->root, path->unpackedPath.concat(leaves[i].suffix)};
        checkWrite(key, targetEnv);
        targetEnv[key] = TypeConverter::coerceSort(values[i].second, leaves[i].sort);
    }
}

void TargetWriter::checkWrite(const EnvKey& key, const Env& targetEnv) const {
    if (process_.afterDelay && ctx_.findSignal(key)) {
        throw ConvertError("assignment to '" + std::string(key.root->name) + key.path.str() +
                           "' after a delay in an initial block is not supported");
    }
    if (process_.region == Region::Function && ctx_.findSignal(key)) {
        throw ConvertError("a function called in an expression assigns '" +
                           std::string(key.root->name) + key.path.str() +
                           "', which is declared outside it; such side effects are not supported");
    }
    if (process_.pendingNba && &targetEnv == process_.pendingNba && !ctx_.findSignal(key)) {
        throw ConvertError("non-blocking assignment to the local variable '" +
                           std::string(key.root->name) + "' is not supported");
    }
    if (process_.pendingNba && &targetEnv != process_.pendingNba &&
        process_.pendingNba->contains(key)) {
        throw ConvertError("blocking assignment to '" + std::string(key.root->name) +
                           key.path.str() +
                           "' after a non-blocking assignment to it in the same block is not "
                           "supported");
    }
}

void TargetWriter::writeDynamic(const ast::Expression& lhs, const LeafValueList& values,
                                Env& blockingEnv, Env& targetEnv) {
    const auto targets = expr_.paths().dynamicTargets(lhs, blockingEnv);
    const auto leaves = TypeConverter::flattenLeaves(*lhs.type);

    std::vector<EnvKey> slicedKeys; // in order of first occurrence
    std::unordered_map<EnvKey, std::vector<const DynamicTarget*>, EnvKeyHash> slices;
    for (const auto& t : targets) {
        if (t.path.hasSlice) {
            auto& group = slices[t.path.key()];
            if (group.empty())
                slicedKeys.push_back(t.path.key());
            group.push_back(&t);
            continue;
        }
        for (size_t i = 0; i < leaves.size(); ++i) {
            const EnvKey key{t.path.root, t.path.unpackedPath.concat(leaves[i].suffix)};
            checkWrite(key, targetEnv);
            const ir::ExprPtr cur = currentValue(key, blockingEnv, targetEnv);
            targetEnv[key] = ir::mkIte(
                t.cond, TypeConverter::coerceSort(values[i].second, leaves[i].sort), cur);
        }
    }
    if (slicedKeys.empty())
        return;
    const ir::ExprPtr value = TypeConverter::coerceSort(
        values.at(0).second, ir::Sort::bv(static_cast<uint32_t>(lhs.type->getBitWidth())));
    for (const auto& key : slicedKeys)
        writeDynamicSlices(key, slices.at(key), value, blockingEnv, targetEnv);
}

void TargetWriter::writeDynamicSlices(const EnvKey& key,
                                      const std::vector<const DynamicTarget*>& slices,
                                      const ir::ExprPtr& value, Env& blockingEnv, Env& targetEnv) {
    checkWrite(key, targetEnv);
    const ir::ExprPtr cur = currentValue(key, blockingEnv, targetEnv);
    // Build each run of bits that the same choices affect exactly once.
    std::set<uint32_t> bounds{0, cur->sort.width};
    for (const auto* t : slices) {
        bounds.insert(t->path.lo);
        bounds.insert(t->path.hi + 1);
    }
    std::vector<ir::ExprPtr> parts; // most significant first
    for (auto it = std::next(bounds.begin()); it != bounds.end(); ++it) {
        const uint32_t lo = *std::prev(it);
        const uint32_t hi = *it - 1;
        ir::ExprPtr bits = ir::mkExtract(cur, hi, lo);
        for (const auto* t : slices) {
            if (t->path.lo <= lo && hi <= t->path.hi) {
                const uint32_t from = lo - t->path.lo + t->skip;
                bits = ir::mkIte(t->cond, ir::mkExtract(value, from + hi - lo, from), bits);
            }
        }
        parts.insert(parts.begin(), std::move(bits));
    }
    targetEnv[key] = parts.size() == 1 ? TypeConverter::coerceSort(parts[0], cur->sort)
                                       : ir::mkExpr(ir::Op::Concat, cur->sort, std::move(parts));
}

} // namespace formalrnm::frontend
