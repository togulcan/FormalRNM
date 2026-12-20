// SPDX-License-Identifier: MIT
#include "convert_context.hpp"

#include "convert.hpp"
#include "frontend.hpp"
#include "type_converter.hpp"

#include <slang/ast/EvalContext.h>
#include <slang/ast/Expression.h>
#include <slang/ast/expressions/SelectExpressions.h>
#include <slang/ast/symbols/InstanceSymbols.h>
#include <slang/ast/types/Type.h>
#include <slang/driver/Driver.h>
#include <slang/numeric/ConstantValue.h>
#include <slang/text/SourceLocation.h>
#include <slang/text/SourceManager.h>

#include <algorithm>
#include <filesystem>

namespace formalrnm::frontend {

namespace ast = slang::ast;

ConvertContext::ConvertContext(Design& design) :
    design_(design), sm_(design.driver().sourceManager) {
    ts_.top = std::string(design_.top().name);
}

const ast::InstanceSymbol& ConvertContext::topInstance() const {
    return design_.top();
}

std::string ConvertContext::locString(slang::SourceLocation loc) const {
    if (!loc)
        return {};
    auto file = sm_.getFileName(loc);
    auto line = sm_.getLineNumber(loc);
    std::string base = std::filesystem::path(file).filename().string();
    return base + ":" + std::to_string(line);
}

std::optional<int64_t> ConvertContext::evalConstInt(const ast::Expression& expr) const {
    ast::EvalContext ctx(design_.top());
    auto cv = expr.eval(ctx);
    if (!cv || !cv.isInteger())
        return std::nullopt;
    return cv.integer().as<int64_t>();
}

std::pair<uint32_t, uint32_t> ConvertContext::evalRangeBoundsFromInts(
    const ast::RangeSelectExpression& sel, int64_t lVal, int64_t rVal) const {
    auto range = sel.value().type->getFixedRange();
    int32_t lIdx = 0;
    int32_t rIdx = 0;
    switch (sel.getSelectionKind()) {
        case ast::RangeSelectionKind::Simple:
            lIdx = range.translateIndex(static_cast<int32_t>(lVal));
            rIdx = range.translateIndex(static_cast<int32_t>(rVal));
            break;
        case ast::RangeSelectionKind::IndexedUp: {
            int32_t base = range.translateIndex(static_cast<int32_t>(lVal));
            int32_t width = static_cast<int32_t>(rVal);
            rIdx = base;
            lIdx = base + width - 1;
            break;
        }
        case ast::RangeSelectionKind::IndexedDown: {
            int32_t base = range.translateIndex(static_cast<int32_t>(lVal));
            int32_t width = static_cast<int32_t>(rVal);
            lIdx = base;
            rIdx = base - width + 1;
            break;
        }
    }
    uint32_t hi = static_cast<uint32_t>(std::max(lIdx, rIdx));
    uint32_t lo = static_cast<uint32_t>(std::min(lIdx, rIdx));
    return {hi, lo};
}

std::pair<uint32_t, uint32_t> ConvertContext::evalRangeBounds(
    const ast::RangeSelectExpression& sel) const {
    auto lOpt = evalConstInt(sel.left());
    auto rOpt = evalConstInt(sel.right());
    if (!lOpt || !rOpt)
        throw ConvertError("non-constant range-select bounds are not supported");
    return evalRangeBoundsFromInts(sel, *lOpt, *rOpt);
}

ir::SignalId ConvertContext::registerSignal(EnvKey key, ir::Signal sig) {
    auto id = ts_.addSignal(std::move(sig));
    symToSig_[std::move(key)] = id;
    return id;
}

ir::SignalId ConvertContext::registerSignal(const ast::Symbol* sym, ir::Signal sig) {
    return registerSignal(EnvKey{sym, ""}, std::move(sig));
}

std::optional<ir::SignalId> ConvertContext::findSignal(const EnvKey& key) const {
    if (auto it = symToSig_.find(key); it != symToSig_.end())
        return it->second;
    return std::nullopt;
}

std::optional<ir::SignalId> ConvertContext::findSignal(const ast::Symbol* sym) const {
    return findSignal(EnvKey{sym, ""});
}

ir::ExprPtr ConvertContext::readSymbol(const ast::Symbol& sym, const Env& blockingEnv,
                                       const std::string& path) const {
    EnvKey key{&sym, path};
    if (auto it = blockingEnv.find(key); it != blockingEnv.end())
        return it->second;
    if (auto it = symToSig_.find(key); it != symToSig_.end())
        return ts_.ref(it->second);
    throw ConvertError("reference to unknown symbol: " + std::string(sym.name) + path);
}

void ConvertContext::bindWireDriver(ir::SignalId id, const ir::ExprPtr& rhs) {
    auto& sig = ts_.signals[id];
    sig.kind = ir::SignalKind::Wire;
    sig.def = TypeConverter::coerceSort(rhs, sig.sort);
}

void ConvertContext::bindWireSliceDriver(ir::SignalId id, uint32_t hi, uint32_t lo,
                                         const ir::ExprPtr& rhs) {
    auto& sig = ts_.signals[id];
    sig.kind = ir::SignalKind::Wire;
    ir::ExprPtr base = sig.def ? sig.def : TypeConverter::defaultZero(sig.sort);
    sig.def = TypeConverter::replaceSlice(base, sig.sort.width, hi, lo, rhs);
}

void ConvertContext::bindStateInit(ir::SignalId id, const ir::ExprPtr& val) {
    auto& sig = ts_.signals[id];
    sig.kind = ir::SignalKind::State;
    sig.init = TypeConverter::coerceSort(val, sig.sort);
}

void ConvertContext::bindStateNext(ir::SignalId id, const ir::ExprPtr& val) {
    auto& sig = ts_.signals[id];
    sig.kind = ir::SignalKind::State;
    sig.next = TypeConverter::coerceSort(val, sig.sort);
}

ir::SignalId ConvertContext::synthesizeMonitor(const std::string& prefix, const ir::Sort& sort,
                                               const ir::ExprPtr& init, const ir::ExprPtr& next) {
    std::string name = "__mon_" + prefix + "_" + std::to_string(monCounter_++);
    return ts_.addSignal({
        .name = std::move(name),
        .sort = sort,
        .kind = ir::SignalKind::State,
        .next = next,
        .init = init,
        .isMonitor = true,
    });
}

std::string ConvertContext::nextPropertyName(ir::Property::Kind kind, bool concurrent,
                                             const std::string& label) {
    if (!label.empty())
        return label;
    const char* prefix = nullptr;
    switch (kind) {
        case ir::Property::Kind::Assert:
            prefix = concurrent ? "prop_assert_" : "assert_";
            break;
        case ir::Property::Kind::Assume:
            prefix = concurrent ? "prop_assume_" : "assume_";
            break;
        case ir::Property::Kind::Cover:
            prefix = concurrent ? "prop_cover_" : "cover_";
            break;
    }
    return std::string(prefix) + std::to_string(propCounter_++);
}

void ConvertContext::addProperty(ir::Property prop) {
    ts_.properties.push_back(std::move(prop));
}

std::optional<uint32_t> ConvertContext::findDynamicArraySize(const ast::Symbol* sym) const {
    if (auto it = dynArraySizes_.find(sym); it != dynArraySizes_.end())
        return it->second;
    return std::nullopt;
}

void ConvertContext::setDynamicArraySize(const ast::Symbol* sym, uint32_t size) {
    dynArraySizes_[sym] = size;
}

void ConvertContext::eraseDynamicArraySize(const ast::Symbol* sym) {
    dynArraySizes_.erase(sym);
}

void ConvertContext::recordInOutAlias(const ast::Symbol* childPortSym, const EnvKey& parentTarget) {
    EnvKey canonical = resolveInOutAlias(parentTarget.root, parentTarget.path);
    inOutAliasMap_[childPortSym] = canonical;
    inOutAliasList_.emplace_back(childPortSym, std::move(canonical));
}

ConvertContext::EnvKey ConvertContext::resolveInOutAlias(const ast::Symbol* sym,
                                                         const std::string& path) const {
    EnvKey cur{sym, path};
    // Guard against cyclic aliases with a small hop cap.
    for (uint32_t hop = 0; hop < 64; ++hop) {
        auto it = inOutAliasMap_.find(cur.root);
        if (it == inOutAliasMap_.end())
            break;
        cur.root = it->second.root;
        cur.path = it->second.path + cur.path;
    }
    return cur;
}

void ConvertContext::addNetDriver(const EnvKey& canonicalTarget, const ast::Type& valueType,
                                  LeafValueList values) {
    auto it = netDriverIdx_.find(canonicalTarget);
    if (it == netDriverIdx_.end()) {
        size_t idx = netDrivers_.size();
        netDriverIdx_.emplace(canonicalTarget, idx);
        netDrivers_.push_back({
            .canonicalTarget = canonicalTarget,
            .valueType = &valueType,
            .drivers = {std::move(values)},
        });
        return;
    }
    netDrivers_[it->second].drivers.push_back(std::move(values));
}

} // namespace formalrnm::frontend
