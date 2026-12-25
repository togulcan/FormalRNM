// SPDX-License-Identifier: MIT
#include "convert_context.hpp"

#include "clock_alias.hpp"
#include "expr_visitor.hpp"
#include "frontend.hpp"
#include "loop_check.hpp"
#include "type_converter.hpp"

#include <slang/ast/Compilation.h>
#include <slang/ast/EvalContext.h>
#include <slang/ast/Expression.h>
#include <slang/ast/expressions/SelectExpressions.h>
#include <slang/ast/symbols/BlockSymbols.h>
#include <slang/ast/symbols/InstanceSymbols.h>
#include <slang/ast/symbols/MemberSymbols.h>
#include <slang/ast/types/Type.h>
#include <slang/driver/Driver.h>
#include <slang/numeric/ConstantValue.h>
#include <slang/text/SourceLocation.h>

#include <algorithm>
#include <unordered_set>

namespace formalrnm::frontend {

namespace ast = slang::ast;

ConvertContext::ConvertContext(Design& design, ConvertOptions options) :
    design_(design),
    options_(std::move(options)),
    diag_(design.driver().sourceManager, ts_.warnings),
    symbols_(ts_),
    drivers_(ts_, diag_),
    clocks_(ts_, symbols_, diag_, options_.multiClock),
    delays_(ts_, clocks_, diag_) {
    ts_.top = std::string(design_.top().name);
    ts_.eventDriven = options_.multiClock;
}

void ConvertContext::configureReset() {
    if (!options_.reset)
        return;
    const std::string& name = options_.reset->signal;
    auto id = ts_.find(name);
    if (!id) {
        throw ConvertError("configured reset signal '" + name + "' not found in top module '" +
                           ts_.top + "'");
    }
    const auto& sig = ts_.signals[*id];
    if (!sig.sort.isBV() || sig.sort.width != 1) {
        throw ConvertError("configured reset signal '" + name + "' must be a 1-bit signal (got " +
                           sig.sort.str() + ")");
    }
    resetSigId_ = *id;
}

const ast::InstanceSymbol& ConvertContext::topInstance() const {
    return design_.top();
}

const ast::Expression* ConvertContext::defaultDisable() const {
    return scope_ ? design_.compilation().getDefaultDisable(*scope_) : nullptr;
}

const ast::TimingControl* ConvertContext::defaultClocking() const {
    const auto* symbol = scope_ ? design_.compilation().getDefaultClocking(*scope_) : nullptr;
    return symbol ? &symbol->as<ast::ClockingBlockSymbol>().getEvent() : nullptr;
}

ir::SignalId ConvertContext::resolveWireAlias(ir::SignalId id) const {
    return frontend::resolveWireAlias(ts_, id);
}

std::optional<int64_t> ConvertContext::evalConstInt(const ast::Expression& expr) const {
    ast::EvalContext ctx(design_.top());
    auto cv = expr.eval(ctx);
    if (!cv || !cv.isInteger())
        return std::nullopt;
    return cv.integer().as<int64_t>();
}

std::pair<uint32_t, uint32_t> ConvertContext::evalRangeBounds(
    const ast::RangeSelectExpression& sel, int64_t left, int64_t right) {
    auto range = sel.value().type->getFixedRange();
    int32_t lIdx = 0;
    int32_t rIdx = 0;
    switch (sel.getSelectionKind()) {
        case ast::RangeSelectionKind::Simple:
            lIdx = range.translateIndex(static_cast<int32_t>(left));
            rIdx = range.translateIndex(static_cast<int32_t>(right));
            break;
        // The width counts upwards or downwards in terms of the declared indices, which run
        // against the bit positions in an ascending range such as `[0:7]`.
        case ast::RangeSelectionKind::IndexedUp:
            lIdx = range.translateIndex(static_cast<int32_t>(left));
            rIdx = range.translateIndex(static_cast<int32_t>(left + right - 1));
            break;
        case ast::RangeSelectionKind::IndexedDown:
            lIdx = range.translateIndex(static_cast<int32_t>(left));
            rIdx = range.translateIndex(static_cast<int32_t>(left - right + 1));
            break;
    }
    uint32_t hi = static_cast<uint32_t>(std::max(lIdx, rIdx));
    uint32_t lo = static_cast<uint32_t>(std::min(lIdx, rIdx));
    return {hi, lo};
}

// --- Registers --------------------------------------------------------------

void ConvertContext::bindStateNext(ir::SignalId id, const ir::ExprPtr& val,
                                   const std::string& loc) {
    drivers_.bindStateNext(id, val, loc);
    if (auto* region = clocks_.currentRegion())
        region->registers.push_back(id);
}

void ConvertContext::bindAsyncReset(ir::SignalId id, const ir::ExprPtr& active,
                                    const ir::ExprPtr& val) {
    AsyncReset ar{id, active, TypeConverter::coerceSort(val, ts_.signals[id].sort)};
    if (!isPureConstExpr(ar.value))
        return;
    if (auto* region = clocks_.currentRegion())
        region->asyncResets.push_back(std::move(ar));
    else
        asyncResets_.push_back(std::move(ar));
}

void ConvertContext::applyAsyncResets() {
    // An asynchronous reset takes effect as soon as it is asserted, so a clock edge that samples
    // the reset as active also samples the register's reset value. Split each such register `q`
    // into a hidden flop plus `q = reset_active ? reset_value : flop`.
    auto dependsOn = [&](const ir::ExprPtr& root, ir::SignalId target) {
        std::vector<ir::SignalId> work;
        ir::VisitedSet visited;
        std::unordered_set<ir::SignalId> seen;
        auto addVars = [&](const ir::ExprPtr& e) {
            ir::forEachVar(e, visited, [&](ir::SignalId id) { work.push_back(id); });
        };
        addVars(root);
        while (!work.empty()) {
            ir::SignalId id = work.back();
            work.pop_back();
            if (id == target)
                return true;
            if (seen.insert(id).second && ts_.signals[id].kind == ir::SignalKind::Wire)
                addVars(ts_.signals[id].def);
        }
        return false;
    };

    for (const auto& ar : asyncResets_) {
        if (ts_.signals[ar.reg].kind != ir::SignalKind::State)
            continue;
        const std::string name = ts_.signals[ar.reg].name;
        if (dependsOn(ar.active, ar.reg)) {
            diag_.warn("asynchronous reset of '" + name +
                       "' depends on the register itself; it is modelled as a synchronous reset");
            continue;
        }
        auto flop = synthesizeMonitor("areg_" + name, ts_.signals[ar.reg].sort,
                                      ts_.signals[ar.reg].init, ts_.signals[ar.reg].next);
        auto& sig = ts_.signals[ar.reg];
        sig.kind = ir::SignalKind::Wire;
        sig.init = nullptr;
        sig.next = nullptr;
        sig.def = ir::mkIte(ar.active, ar.value, ts_.ref(flop));
    }
}

// --- Generated signals ------------------------------------------------------

ir::SignalId ConvertContext::synthesizeMonitor(const std::string& prefix, const ir::Sort& sort,
                                               const ir::ExprPtr& init, const ir::ExprPtr& next) {
    std::string name = "__mon_" + prefix + "_" + std::to_string(monCounter_++);
    auto id = ts_.addSignal({
        .name = std::move(name),
        .sort = sort,
        .kind = ir::SignalKind::State,
        .next = next,
        .init = init,
        .isMonitor = true,
    });
    if (auto* region = clocks_.currentRegion())
        region->monitors.push_back(id);
    else if (clocks_.multiClock() && !finalizing_)
        throw ConvertError("sampled value function outside a clocked block or assertion is not "
                           "supported in multi-clock mode");

    return id;
}

ir::ExprPtr ConvertContext::atStart() {
    if (!atStart_) {
        atStart_ = ts_.addSignal({
            .name = "__mon_at_start",
            .sort = ir::Sort::boolean(),
            .kind = ir::SignalKind::State,
            .next = ir::mkFalse(),
            .init = ir::mkTrue(),
            .isMonitor = true,
        });
    }
    return ts_.ref(*atStart_);
}

ir::SignalId ConvertContext::synthesizeObligation(const std::string& prefix,
                                                  const ir::ExprPtr& next) {
    const auto id = synthesizeMonitor(prefix, ir::Sort::boolean(), ir::mkFalse(), next);
    if (auto* region = clocks_.currentRegion())
        region->obligations.push_back(id);
    return id;
}

ir::ExprPtr ConvertContext::registerRegionDisable(const ir::ExprPtr& cond) {
    auto* region = clocks_.currentRegion();
    if (!region)
        return cond;
    auto id = ts_.addSignal({
        .name = "__mon_disable_" + std::to_string(monCounter_++),
        .sort = ir::Sort::boolean(),
        .kind = ir::SignalKind::Wire,
        .def = cond,
        .isMonitor = true,
    });
    region->disable = ts_.ref(id);
    return region->disable;
}

ir::SignalId ConvertContext::synthesizeUnknown(const ir::Sort& sort, const std::string& loc) {
    auto id = ts_.addSignal({
        .name = "__x_" + std::to_string(unknownCounter_++),
        .sort = sort,
        .kind = ir::SignalKind::Input,
        .location = loc,
    });

    diag_.warnOnce("X/Z literal" + atLocation(loc) + " is modelled as an arbitrary value each " +
                   ts_.stepName() +
                   " (sound for assertions; a cover that depends on it may not be reachable in "
                   "simulation)");
    return id;
}

ir::ExprPtr ConvertContext::prunableUnknown(const std::string& name, const ir::Sort& sort,
                                            const std::string& loc, std::string warning) {
    const auto id = ts_.addSignal({
        .name = "__x_" + std::to_string(unknownCounter_++) + "_" + name,
        .sort = sort,
        .kind = ir::SignalKind::Input,
        .location = loc,
    });
    locals_.add(id, std::move(warning));
    return ts_.ref(id);
}

ir::ExprPtr ConvertContext::uninitializedLocal(const ast::Symbol& var, const AggregatePath& path,
                                               const ir::Sort& sort) {
    const std::string name = std::string(var.name) + path.str();
    const std::string loc = locString(var.location);
    return prunableUnknown(name, sort, loc,
                           "local variable '" + name + "'" + atLocation(loc) +
                               " may be read before it is assigned; its value is then arbitrary");
}

ir::SignalId ConvertContext::registerPersistentLocal(const ast::Symbol& var,
                                                     const AggregatePath& path,
                                                     const ir::Sort& sort) {
    std::string block;
    if (const auto* parent = var.getParentScope()) {
        const auto& sym = parent->asSymbol();
        if (sym.kind == ast::SymbolKind::StatementBlock && !sym.name.empty())
            block = std::string(sym.name) + ".";
    }
    const auto id = symbols_.add(EnvKey{&var, path},
                                   {
                                       .name = scopePrefix_ + block + std::string(var.name) +
                                               path.str(),
                                       .sort = sort,
                                       .kind = ir::SignalKind::Input,
                                       .location = locString(var.location),
                                   });
    locals_.add(id, {});
    return id;
}

// --- Properties ---------------------------------------------------------------

std::string ConvertContext::nextPropertyName(ir::Property::Kind kind, bool concurrent,
                                             const std::string& label) {
    if (!label.empty())
        return scopePrefix_ + label;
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
    return scopePrefix_ + prefix + std::to_string(propCounter_++);
}

void ConvertContext::addProperty(ir::Property prop) {
    ts_.properties.push_back(std::move(prop));
    if (auto* region = clocks_.currentRegion())
        region->properties.push_back(ts_.properties.size() - 1);
}

void ConvertContext::checkOnlyAtStart(size_t property, bool isSettled) {
    auto& prop = ts_.properties.at(property);
    prop.enable = ir::mkAnd(atStart(), prop.enable);
    if (!isSettled)
        startProperties_.push_back(property);
}

void ConvertContext::truncateProperties(size_t count) {
    ts_.properties.resize(count);
    clocks_.truncateProperties(count);
}

void ConvertContext::makePropertyNamesUnique() {
    // A label can occur several times in one scope: in an unrolled loop, or in a function that
    // is called more than once.
    std::unordered_map<std::string, uint32_t> uses;
    for (auto& prop : ts_.properties) {
        const uint32_t n = ++uses[prop.name];
        if (n > 1)
            prop.name += "#" + std::to_string(n);
    }
}

// --- Current position -----------------------------------------------------------

std::optional<uint32_t> ConvertContext::findDynamicArraySize(const ast::Symbol* sym) const {
    const auto it = dynArraySizes_.find(sym);
    return it == dynArraySizes_.end() ? std::nullopt : it->second;
}

void ConvertContext::markUsedPast(uint32_t ticks) {
    activePastReqs_.ticks = std::max(activePastReqs_.ticks, ticks);
}

void ConvertContext::markUsedGatedPast(uint32_t ticks, ir::ExprPtr gate) {
    activePastReqs_.gated.push_back({ticks, std::move(gate)});
}

void ConvertContext::finalizeAndValidate() {
    finalizing_ = true;
    drivers_.finalizeUndrivenBits();
    drivers_.finalizeInitializers();
    for (const auto property : startProperties_)
        ts_.properties.at(property).forEachExpr([&](ir::ExprPtr& e) { drivers_.readAtStart(e); });
    applyAsyncResets();
    clocks_.finalizeGlobalClock();
    delays_.finalize();
    rejectCombinationalLoops(ts_);
    if (clocks_.multiClock()) {
        lowerClockRegions(ts_, clocks_.regions());
        delays_.finishLowering();
    }
    makePropertyNamesUnique();
}

} // namespace formalrnm::frontend
