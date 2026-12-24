// SPDX-License-Identifier: MIT
#include "convert_context.hpp"

#include "convert.hpp"
#include "frontend.hpp"
#include "ir_simplify.hpp"
#include "type_converter.hpp"

#include <slang/ast/Compilation.h>
#include <slang/ast/EvalContext.h>
#include <slang/ast/Expression.h>
#include <slang/ast/TimingControl.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/expressions/SelectExpressions.h>
#include <slang/ast/symbols/BlockSymbols.h>
#include <slang/ast/symbols/InstanceSymbols.h>
#include <slang/ast/symbols/MemberSymbols.h>
#include <slang/ast/types/Type.h>
#include <slang/driver/Driver.h>
#include <slang/numeric/ConstantValue.h>
#include <slang/text/SourceLocation.h>
#include <slang/text/SourceManager.h>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <unordered_set>

namespace formalrnm::frontend {

namespace ast = slang::ast;

namespace {

bool exprReferencesAnyVar(const ir::ExprPtr& e, std::unordered_set<const ir::Expr*>& visited) {
    if (!e || !visited.insert(e.get()).second)
        return false;
    if (e->op == ir::Op::Var)
        return true;
    for (const auto& arg : e->args) {
        if (exprReferencesAnyVar(arg, visited))
            return true;
    }
    return false;
}

bool isPureConstExpr(const ir::ExprPtr& e) {
    std::unordered_set<const ir::Expr*> visited;
    return e && !exprReferencesAnyVar(e, visited);
}

bool exprSameConst(const ir::ExprPtr& a, const ir::ExprPtr& b) {
    if (a == b)
        return true;
    if (!a || !b || a->op != b->op || !(a->sort == b->sort))
        return false;
    if (a->op == ir::Op::ConstBV)
        return a->bits() == b->bits();
    if (a->op == ir::Op::ConstReal)
        return a->text() == b->text();
    return false;
}

void collectExprVars(const ir::ExprPtr& e, std::vector<ir::SignalId>& out,
                     std::unordered_set<const ir::Expr*>& visited) {
    if (!e || !visited.insert(e.get()).second)
        return;
    if (e->op == ir::Op::Var) {
        out.push_back(e->var());
        return;
    }
    for (const auto& arg : e->args)
        collectExprVars(arg, out, visited);
}

void collectSelfRefsInSubexpr(const ir::ExprPtr& e, ir::SignalId selfId, uint32_t totalW,
                              uint32_t outLo, uint32_t outHi,
                              std::vector<std::vector<uint32_t>>& bitDeps,
                              std::unordered_set<const ir::Expr*>& visited) {
    if (!e || !visited.insert(e.get()).second)
        return;
    if (e->op == ir::Op::Extract && e->args.size() == 1 && e->args[0] &&
        e->args[0]->op == ir::Op::Var && e->args[0]->var() == selfId) {
        for (uint32_t ob = outLo; ob <= outHi && ob < totalW; ++ob) {
            for (uint32_t ib = e->lo(); ib <= e->hi() && ib < totalW; ++ib)
                bitDeps[ob].push_back(ib);
        }
        return;
    }
    if (e->op == ir::Op::Var && e->var() == selfId) {
        for (uint32_t ob = outLo; ob <= outHi && ob < totalW; ++ob) {
            for (uint32_t ib = 0; ib < totalW; ++ib)
                bitDeps[ob].push_back(ib);
        }
        return;
    }
    for (const auto& arg : e->args)
        collectSelfRefsInSubexpr(arg, selfId, totalW, outLo, outHi, bitDeps, visited);
}

void collectConcatBitDeps(const ir::ExprPtr& e, ir::SignalId selfId, uint32_t totalW,
                          uint32_t outLo, uint32_t outHi,
                          std::vector<std::vector<uint32_t>>& bitDeps) {
    if (!e)
        return;
    if (e->op == ir::Op::Concat) {
        // Concat args are MSB-first.
        uint32_t curHi = outHi;
        for (const auto& part : e->args) {
            uint32_t pw = part->sort.width;
            if (pw == 0 || curHi + 1 < pw)
                break;
            uint32_t partLo = curHi + 1 - pw;
            collectConcatBitDeps(part, selfId, totalW, partLo, curHi, bitDeps);
            if (partLo == 0)
                break;
            curHi = partLo - 1;
        }
        return;
    }
    std::unordered_set<const ir::Expr*> visited;
    collectSelfRefsInSubexpr(e, selfId, totalW, outLo, outHi, bitDeps, visited);
}

bool hasBitLevelSelfLoop(const ir::Signal& sig, ir::SignalId selfId) {
    if (!sig.sort.isBV() || sig.sort.width == 0 || sig.sort.width > 128 || !sig.def)
        return true;
    const uint32_t w = sig.sort.width;
    std::vector<std::vector<uint32_t>> bitDeps(w);
    collectConcatBitDeps(sig.def, selfId, w, 0, w - 1, bitDeps);

    std::vector<uint8_t> color(w, 0);
    std::function<bool(uint32_t)> dfs = [&](uint32_t u) -> bool {
        color[u] = 1;
        for (uint32_t v : bitDeps[u]) {
            if (v >= w)
                continue;
            if (color[v] == 1)
                return true;
            if (color[v] == 0 && dfs(v))
                return true;
        }
        color[u] = 2;
        return false;
    };
    for (uint32_t b = 0; b < w; ++b) {
        if (color[b] == 0 && dfs(b))
            return true;
    }
    return false;
}

/// A ConvertError whose message already names the offending source line.
class LocatedConvertError final : public ConvertError {
public:
    using ConvertError::ConvertError;
};

/// A modport port stands for the interface member it exposes.
const ast::Symbol* canonicalSymbol(const ast::Symbol* sym) {
    while (sym && sym->kind == ast::SymbolKind::ModportPort) {
        const auto* inner = sym->as<ast::ModportPortSymbol>().internalSymbol;
        if (!inner)
            break;
        sym = inner;
    }
    return sym;
}

std::string formatLocSuffix(const std::string& loc) {
    return loc.empty() ? std::string{} : (" at " + loc);
}

} // namespace

ConvertContext::ConvertContext(Design& design, ConvertOptions options) :
    design_(design), sm_(design.driver().sourceManager), options_(std::move(options)) {
    ts_.top = std::string(design_.top().name);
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

ir::SignalId ConvertContext::resolveWireAlias(const ir::TransitionSystem& ts, ir::SignalId id) {
    for (uint32_t hop = 0; hop < 64 && id < ts.signals.size(); ++hop) {
        const auto& sig = ts.signals[id];
        if (sig.kind != ir::SignalKind::Wire || !sig.def || sig.def->op != ir::Op::Var)
            break;
        if (sig.def->var() == id)
            break;
        id = sig.def->var();
    }
    return id;
}

const ast::Expression* ConvertContext::defaultDisable() const {
    return scope_ ? design_.compilation().getDefaultDisable(*scope_) : nullptr;
}

void ConvertContext::rethrowWithLocation(const ConvertError& err, slang::SourceLocation loc) const {
    const std::string at = locString(loc);
    const std::string msg = err.what();
    const std::string file = at.substr(0, at.rfind(':') + 1);
    if (at.empty() || dynamic_cast<const LocatedConvertError*>(&err) ||
        msg.find(file) != std::string::npos)
        throw LocatedConvertError(msg);
    throw LocatedConvertError(msg + " at " + at);
}

const ast::InstanceSymbol& ConvertContext::topInstance() const {
    return design_.top();
}

void ConvertContext::addWarning(std::string msg) {
    ts_.warnings.push_back(std::move(msg));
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
        // The width counts upwards or downwards in terms of the declared indices, which run
        // against the bit positions in an ascending range such as `[0:7]`.
        case ast::RangeSelectionKind::IndexedUp:
            lIdx = range.translateIndex(static_cast<int32_t>(lVal));
            rIdx = range.translateIndex(static_cast<int32_t>(lVal + rVal - 1));
            break;
        case ast::RangeSelectionKind::IndexedDown:
            lIdx = range.translateIndex(static_cast<int32_t>(lVal));
            rIdx = range.translateIndex(static_cast<int32_t>(lVal - rVal + 1));
            break;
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

ConvertContext::SignalDriverInfo& ConvertContext::driverInfo(ir::SignalId id) {
    if (driverInfos_.size() <= id)
        driverInfos_.resize(static_cast<size_t>(id) + 1);
    return driverInfos_[id];
}

bool ConvertContext::anyBitDriven(const std::vector<bool>& bits) {
    for (bool b : bits) {
        if (b)
            return true;
    }
    return false;
}

ir::SignalId ConvertContext::registerSignal(EnvKey key, ir::Signal sig) {
    auto id = ts_.addSignal(std::move(sig));
    driverInfos_.resize(ts_.signals.size());
    symToSig_[std::move(key)] = id;
    return id;
}

ir::SignalId ConvertContext::registerSignal(const ast::Symbol* sym, ir::Signal sig) {
    return registerSignal(EnvKey{sym, {}}, std::move(sig));
}

std::optional<ir::SignalId> ConvertContext::findSignal(const EnvKey& key) const {
    if (auto it = symToSig_.find(key); it != symToSig_.end())
        return it->second;
    if (const auto* canon = canonicalSymbol(key.root); canon != key.root)
        return findSignal(EnvKey{canon, key.path});
    return std::nullopt;
}

std::optional<ir::SignalId> ConvertContext::findSignal(const ast::Symbol* sym) const {
    return findSignal(EnvKey{sym, {}});
}

ir::ExprPtr ConvertContext::readSymbol(const ast::Symbol& sym, const Env& blockingEnv,
                                       const AggregatePath& path) const {
    EnvKey key{&sym, path};
    if (auto it = blockingEnv.find(key); it != blockingEnv.end())
        return it->second;
    if (auto it = symToSig_.find(key); it != symToSig_.end())
        return ts_.ref(it->second);
    if (const auto* canon = canonicalSymbol(&sym); canon != &sym)
        return readSymbol(*canon, blockingEnv, path);
    throw ConvertError("reference to unknown symbol: " + std::string(sym.name) + path.str());
}

void ConvertContext::bindWireDriver(ir::SignalId id, const ir::ExprPtr& rhs,
                                    const std::string& loc) {
    auto& sig = ts_.signals[id];
    auto& info = driverInfo(id);
    if (info.hasStateNextDriver) {
        throw ConvertError("signal '" + sig.name +
                           "' is driven by both sequential and combinational logic" +
                           formatLocSuffix(loc));
    }
    if (info.hasWholeWireDriver || anyBitDriven(info.drivenWireBits)) {
        throw ConvertError("multiple drivers for signal '" + sig.name + "'" + formatLocSuffix(loc));
    }
    info.hasWholeWireDriver = true;
    info.wireDriverLoc = loc;
    sig.kind = ir::SignalKind::Wire;
    sig.def = TypeConverter::coerceSort(rhs, sig.sort);
}

bool ConvertContext::hasWireSelfLoop(ir::SignalId id) const {
    const auto& sig = ts_.signals.at(id);
    std::vector<ir::SignalId> deps;
    std::unordered_set<const ir::Expr*> visited;
    collectExprVars(sig.def, deps, visited);
    return std::find(deps.begin(), deps.end(), id) != deps.end() && hasBitLevelSelfLoop(sig, id);
}

void ConvertContext::bindWireSliceDriver(ir::SignalId id, uint32_t hi, uint32_t lo,
                                         const ir::ExprPtr& rhs, const std::string& loc) {
    auto& sig = ts_.signals[id];
    auto& info = driverInfo(id);
    if (info.hasStateNextDriver) {
        throw ConvertError("signal '" + sig.name +
                           "' is driven by both sequential and combinational logic" +
                           formatLocSuffix(loc));
    }
    if (info.hasWholeWireDriver) {
        throw ConvertError("multiple drivers for signal '" + sig.name + "'" + formatLocSuffix(loc));
    }
    if (info.drivenWireBits.size() < sig.sort.width)
        info.drivenWireBits.resize(sig.sort.width, false);
    for (uint32_t b = lo; b <= hi && b < sig.sort.width; ++b) {
        if (info.drivenWireBits[b]) {
            throw ConvertError("multiple drivers on overlapping bit slice [" + std::to_string(hi) +
                               ":" + std::to_string(lo) + "] of signal '" + sig.name + "'" +
                               formatLocSuffix(loc));
        }
        info.drivenWireBits[b] = true;
    }
    if (info.wireDriverLoc.empty())
        info.wireDriverLoc = loc;
    sig.kind = ir::SignalKind::Wire;
    ir::ExprPtr base = sig.def ? sig.def : TypeConverter::defaultZero(sig.sort);
    sig.def = TypeConverter::replaceSlice(base, sig.sort.width, hi, lo, rhs);
}

void ConvertContext::bindStateNext(ir::SignalId id, const ir::ExprPtr& val,
                                   const std::string& loc) {
    auto& sig = ts_.signals[id];
    auto& info = driverInfo(id);
    if (info.hasWholeWireDriver || anyBitDriven(info.drivenWireBits)) {
        throw ConvertError("signal '" + sig.name +
                           "' is driven by both sequential and combinational logic" +
                           formatLocSuffix(loc));
    }
    if (info.hasStateNextDriver) {
        throw ConvertError("multiple sequential drivers for signal '" + sig.name + "'" +
                           formatLocSuffix(loc));
    }
    info.hasStateNextDriver = true;
    info.stateDriverLoc = loc;
    if (auto* region = currentRegion())
        region->registers.push_back(id);
    sig.kind = ir::SignalKind::State;
    sig.next = TypeConverter::coerceSort(val, sig.sort);
}

void ConvertContext::bindResetInit(ir::SignalId id, const ir::ExprPtr& val,
                                   const std::string& loc) {
    auto& sig = ts_.signals[id];
    auto& info = driverInfo(id);
    if (info.hasResetInit) {
        throw ConvertError("multiple reset initializers for signal '" + sig.name + "'" +
                           formatLocSuffix(loc));
    }
    info.hasResetInit = true;
    info.resetInit = TypeConverter::coerceSort(val, sig.sort);
}

void ConvertContext::bindAsyncReset(ir::SignalId id, const ir::ExprPtr& active,
                                    const ir::ExprPtr& val) {
    AsyncReset ar{id, active, TypeConverter::coerceSort(val, ts_.signals[id].sort)};
    if (!isPureConstExpr(ar.value))
        return;
    if (auto* region = currentRegion())
        region->asyncResets.push_back(std::move(ar));
    else
        asyncResets_.push_back(std::move(ar));
}

void ConvertContext::bindExplicitInit(ir::SignalId id, const ir::ExprPtr& val, bool fromVarDecl,
                                      const std::string& loc) {
    auto& sig = ts_.signals[id];
    auto& info = driverInfo(id);
    ir::ExprPtr coerced = TypeConverter::coerceSort(val, sig.sort);

    if (fromVarDecl) {
        if (info.hasVarInit) {
            throw ConvertError("multiple variable initializers for signal '" + sig.name + "'" +
                               formatLocSuffix(loc));
        }
        info.hasVarInit = true;
        if (info.hasInitialBlockInit) {
            if (!exprSameConst(coerced, info.explicitInit)) {
                addWarning("initial block overrides variable declaration initializer for signal '" +
                           sig.name + "'" + formatLocSuffix(loc));
            }
            return; // IEEE 1800 §6.8: initial block executes after variable declaration init
        }
        info.explicitInit = std::move(coerced);
        info.initLoc = loc;
    } else {
        if (info.hasInitialBlockInit) {
            throw ConvertError("multiple initial blocks driving signal '" + sig.name + "'" +
                               formatLocSuffix(loc));
        }
        info.hasInitialBlockInit = true;
        if (info.hasVarInit && !exprSameConst(coerced, info.explicitInit)) {
            addWarning("initial block overrides variable declaration initializer for signal '" +
                       sig.name + "'" + formatLocSuffix(loc));
        }
        info.explicitInit = std::move(coerced);
        info.initLoc = loc;
    }
}

ir::SignalId ConvertContext::validateClockSignalEvent(const ast::SignalEventControl& ev,
                                                      bool& isPosEdge) const {
    if (ev.iffCondition != nullptr) {
        throw ConvertError("event control 'iff' clause is not supported" +
                           formatLocSuffix(locString(ev.sourceRange.start())));
    }
    if (ev.edge != ast::EdgeKind::PosEdge && ev.edge != ast::EdgeKind::NegEdge) {
        throw ConvertError(
            "level-sensitive or dual-edge event control is not supported (FormalRNM models a "
            "single synchronous clock edge; use always_comb / always @* for combinational logic)" +
            formatLocSuffix(locString(ev.sourceRange.start())));
    }
    const auto* nv = ev.expr.as_if<ast::ValueExpressionBase>();
    if (!nv) {
        throw ConvertError("complex expression in clock/reset event control is not supported" +
                           formatLocSuffix(locString(ev.sourceRange.start())));
    }
    if (!ev.expr.type->isIntegral() || ev.expr.type->getBitWidth() != 1) {
        throw ConvertError("clock/reset event signal must be a 1-bit integral signal: '" +
                           std::string(nv->symbol.name) + "'" +
                           formatLocSuffix(locString(ev.sourceRange.start())));
    }
    auto id = findSignal(&nv->symbol);
    if (!id) {
        throw ConvertError("unknown signal in clock/reset event control: '" +
                           std::string(nv->symbol.name) + "'" +
                           formatLocSuffix(locString(ev.sourceRange.start())));
    }
    isPosEdge = (ev.edge == ast::EdgeKind::PosEdge);
    return *id;
}

ConvertContext::RegionScope::RegionScope(ConvertContext& ctx, bool isProperty,
                                         std::string location) :
    ctx_(ctx), prev_(ctx.currentRegion_) {
    if (!ctx.multiClock())
        return;
    ClockRegion region;
    region.isProperty = isProperty;
    region.location = std::move(location);
    ctx.regions_.push_back(std::move(region));
    ctx.regionParents_.push_back(prev_);
    ctx.currentRegion_ = ctx.regions_.size() - 1;
}

ClockEvent ConvertContext::resolveEvent(const ast::SignalEventControl& ev) const {
    const std::string at = formatLocSuffix(locString(ev.sourceRange.start()));
    if (ev.iffCondition != nullptr)
        throw ConvertError("event control 'iff' clause is not supported" + at);
    const auto* nv = ev.expr.as_if<ast::ValueExpressionBase>();
    if (!nv)
        throw ConvertError("complex expression in event control is not supported (assign it to a "
                           "signal first)" + at);
    const auto id = findSignal(&nv->symbol);
    if (!id)
        throw ConvertError("unsupported signal in event control: '" + std::string(nv->symbol.name) +
                           "'" + at);
    const auto& sort = ts_.signals[*id].sort;
    const bool isBit = sort.isBV() && sort.width == 1;
    switch (ev.edge) {
        case ast::EdgeKind::PosEdge:
        case ast::EdgeKind::NegEdge:
            if (!isBit)
                throw ConvertError("posedge/negedge requires a 1-bit signal: '" +
                                   std::string(nv->symbol.name) + "'" + at);
            return {*id, ev.edge == ast::EdgeKind::PosEdge ? ClockEvent::Edge::Pos
                                                           : ClockEvent::Edge::Neg};
        case ast::EdgeKind::BothEdges:
            if (!isBit)
                throw ConvertError("edge event requires a 1-bit signal: '" +
                                   std::string(nv->symbol.name) + "'" + at);
            return {*id, ClockEvent::Edge::Change};
        case ast::EdgeKind::None: break;
    }
    return {*id, ClockEvent::Edge::Change, /*atStart=*/true};
}

void ConvertContext::setRegionEvents(std::vector<ClockEvent> events) {
    if (auto* region = currentRegion())
        region->events = std::move(events);
}

void ConvertContext::inheritRegionEvents() {
    auto* region = currentRegion();
    if (!region || !region->events.empty())
        return;
    if (const auto parent = regionParents_[*currentRegion_]; parent)
        region->events = regions_[*parent].events;
    if (region->events.empty()) {
        throw ConvertError("concurrent assertion" + formatLocSuffix(region->location) +
                           " needs an explicit clock in multi-clock mode");
    }
}

ir::ExprPtr ConvertContext::registerRegionDisable(const ir::ExprPtr& cond) {
    auto* region = currentRegion();
    if (!region)
        return cond;
    auto id = ts_.addSignal({
        .name = "__mon_disable_" + std::to_string(monCounter_++),
        .sort = ir::Sort::boolean(),
        .kind = ir::SignalKind::Wire,
        .def = cond,
        .isMonitor = true,
    });
    driverInfos_.resize(ts_.signals.size());
    region->disable = ts_.ref(id);
    return region->disable;
}

void ConvertContext::truncateProperties(size_t count) {
    ts_.properties.resize(count);
    for (auto& region : regions_)
        std::erase_if(region.properties, [&](size_t idx) { return idx >= count; });
}

void ConvertContext::recordSingleClockEvent(const ast::TimingControl& timing) {
    if (multiClock()) {
        if (timing.kind != ast::TimingControlKind::SignalEvent) {
            throw ConvertError("unsupported clocking event (expected a single event)" +
                               formatLocSuffix(locString(timing.sourceRange.start())));
        }
        ClockEvent ev = resolveEvent(timing.as<ast::SignalEventControl>());
        ev.sigId = resolveWireAlias(ev.sigId);
        auto* region = currentRegion();
        if (!region)
            throw ConvertError("clocking event outside a clocked block or assertion" +
                               formatLocSuffix(locString(timing.sourceRange.start())));
        if (region->events.empty() && region->isProperty) {
            region->events = {ev};
            return;
        }
        std::vector<ClockEvent> have = region->events;
        for (auto& h : have)
            h.sigId = resolveWireAlias(h.sigId);
        if (have != std::vector<ClockEvent>{ev}) {
            throw ConvertError("assertions and sampled value functions with more than one clock "
                               "are not supported" +
                               formatLocSuffix(locString(timing.sourceRange.start())));
        }
        return;
    }
    if (timing.kind != ast::TimingControlKind::SignalEvent) {
        throw ConvertError("unsupported clocking event (expected single posedge/negedge clock)" +
                           formatLocSuffix(locString(timing.sourceRange.start())));
    }
    bool isPosEdge = true;
    ir::SignalId sigId =
        validateClockSignalEvent(timing.as<ast::SignalEventControl>(), isPosEdge);
    recordClockUse(sigId, isPosEdge, locString(timing.sourceRange.start()));
}

void ConvertContext::recordClockUse(ir::SignalId sigId, bool isPosEdge, std::string location) {
    if (multiClock())
        return;
    clockUses_.push_back({sigId, isPosEdge, std::move(location)});
}

ir::SignalId ConvertContext::resolveCanonicalClockSignal(ir::SignalId id) const {
    return resolveWireAlias(id);
}

void ConvertContext::finalizeInitializers() {
    for (ir::SignalId id = 0; id < ts_.signals.size(); ++id) {
        if (id >= driverInfos_.size())
            break;
        auto& sig = ts_.signals[id];
        const auto& info = driverInfos_[id];
        const bool hasWireDriver = info.hasWholeWireDriver || anyBitDriven(info.drivenWireBits);

        if (hasWireDriver) {
            if (info.explicitInit) {
                addWarning("initial value on combinational signal '" + sig.name + "'" +
                           formatLocSuffix(info.initLoc) +
                           " is superseded by its combinational driver");
            }
            continue;
        }

        if (info.hasStateNextDriver) {
            if (info.explicitInit && info.resetInit) {
                if (!exprSameConst(info.explicitInit, info.resetInit)) {
                    addWarning("signal '" + sig.name + "' has both an explicit initializer" +
                               formatLocSuffix(info.initLoc) +
                               " and a different async reset value; using explicit initializer for "
                               "initial state");
                }
                sig.init = info.explicitInit;
            } else if (info.resetInit) {
                sig.init = info.resetInit;
            } else if (info.explicitInit) {
                sig.init = info.explicitInit;
            }
            continue;
        }

        // Neither wire driver nor sequential next-state driver: only initializer(s).
        if (info.explicitInit) {
            if (isPureConstExpr(info.explicitInit)) {
                sig.kind = ir::SignalKind::Wire;
                sig.def = info.explicitInit;
            } else {
                sig.kind = ir::SignalKind::State;
                sig.init = info.explicitInit;
                sig.next = nullptr;
            }
        } else if (info.resetInit) {
            sig.kind = ir::SignalKind::State;
            sig.init = info.resetInit;
            sig.next = nullptr;
        }
    }
}

void ConvertContext::applyAsyncResets() {
    // An asynchronous reset takes effect as soon as it is asserted, so a clock edge that samples
    // the reset as active also samples the register's reset value. Split each such register `q`
    // into a hidden flop plus `q = reset_active ? reset_value : flop`.
    auto dependsOn = [&](const ir::ExprPtr& root, ir::SignalId target) {
        std::vector<ir::SignalId> work;
        std::unordered_set<const ir::Expr*> visitedExprs;
        std::unordered_set<ir::SignalId> seen;
        collectExprVars(root, work, visitedExprs);
        while (!work.empty()) {
            ir::SignalId id = work.back();
            work.pop_back();
            if (id == target)
                return true;
            if (!seen.insert(id).second)
                continue;
            if (ts_.signals[id].kind == ir::SignalKind::Wire)
                collectExprVars(ts_.signals[id].def, work, visitedExprs);
        }
        return false;
    };

    for (const auto& ar : asyncResets_) {
        if (ts_.signals[ar.reg].kind != ir::SignalKind::State)
            continue;
        const std::string name = ts_.signals[ar.reg].name;
        if (dependsOn(ar.active, ar.reg)) {
            addWarning("asynchronous reset of '" + name +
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

void ConvertContext::validateClocks() {
    if (clockUses_.empty())
        return;

    std::optional<ir::SignalId> globalClock;
    bool globalPosEdge = true;
    std::string firstLoc;

    auto edgeName = [](bool pos) -> const char* { return pos ? "posedge" : "negedge"; };

    for (const auto& use : clockUses_) {
        ir::SignalId canon = resolveCanonicalClockSignal(use.sigId);
        const auto& canonSig = ts_.signals.at(canon);
        if (canonSig.kind == ir::SignalKind::Input && !canonSig.isTopPort) {
            throw ConvertError("clock '" + canonSig.name + "'" + formatLocSuffix(use.location) +
                               " is an undriven internal signal; the clock must be a top-level "
                               "input port");
        }
        if (canonSig.kind != ir::SignalKind::Input) {
            throw ConvertError(
                "derived or internally driven clock '" + canonSig.name + "'" +
                formatLocSuffix(use.location) +
                " is not supported; FormalRNM models a single top-level synchronous clock "
                "(use --multiclock for event-driven triggers like @(posedge comp_out))");
        }

        if (!globalClock) {
            globalClock = canon;
            globalPosEdge = use.isPosEdge;
            firstLoc = use.location;
        } else if (*globalClock != canon || globalPosEdge != use.isPosEdge) {
            const auto& firstSig = ts_.signals.at(*globalClock);
            throw ConvertError(
                "multiple clock domains or mixed clock edges are not supported: '@(" +
                std::string(edgeName(globalPosEdge)) + " " + firstSig.name + ")'" +
                formatLocSuffix(firstLoc) + " vs '@(" + std::string(edgeName(use.isPosEdge)) +
                " " + canonSig.name + ")'" + formatLocSuffix(use.location) +
                "; use --multiclock to model them");
        }
    }
    ts_.signals.at(*globalClock).clockEdge =
        globalPosEdge ? ir::ClockEdge::Pos : ir::ClockEdge::Neg;
}

void ConvertContext::markClock(ir::TransitionSystem& ts) {
    const auto it = std::find_if(ts.signals.begin(), ts.signals.end(), [](const ir::Signal& s) {
        return s.clockEdge != ir::ClockEdge::None;
    });
    if (it == ts.signals.end())
        return;
    const auto clock = static_cast<ir::SignalId>(it - ts.signals.begin());

    std::vector<bool> isClock(ts.signals.size());
    for (ir::SignalId id = 0; id < ts.signals.size(); ++id)
        isClock[id] = resolveWireAlias(ts, id) == clock;

    auto readsClock = [&](std::initializer_list<ir::ExprPtr> exprs) {
        std::vector<ir::SignalId> vars;
        std::unordered_set<const ir::Expr*> visited;
        for (const auto& e : exprs)
            collectExprVars(e, vars, visited);
        return std::any_of(vars.begin(), vars.end(), [&](ir::SignalId v) { return isClock[v]; });
    };
    std::string reader; // prefer a name from the source to one of a synthesized monitor
    for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
        const auto& sig = ts.signals[id];
        if (isClock[id] || !readsClock({sig.def, sig.next, sig.init}))
            continue;
        if (!sig.isMonitor) {
            reader = "'" + sig.name + "'";
            break;
        }
        reader = "an assertion";
    }
    if (reader.empty() || reader == "an assertion") {
        for (const auto& prop : ts.properties) {
            if (readsClock({prop.cond, prop.enable, prop.antecedent})) {
                reader = "'" + prop.name + "'" + formatLocSuffix(prop.location);
                break;
            }
        }
    }

    if (!reader.empty()) {
        ts.signals[clock].clockEdge = ir::ClockEdge::None;
        ts.warnings.push_back("clock '" + ts.signals[clock].name + "' is read as data by " +
                              reader +
                              "; in single-clock mode it then has an arbitrary value in every "
                              "cycle, so failures and covers may be spurious (use --multiclock to "
                              "model its waveform)");
        return;
    }
    const auto edge = ts.signals[clock].clockEdge;
    for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
        if (isClock[id])
            ts.signals[id].clockEdge = edge;
    }
}

void ConvertContext::validateCombinationalLoops() const {
    const size_t n = ts_.signals.size();
    std::vector<std::vector<ir::SignalId>> adj(n);
    for (ir::SignalId id = 0; id < n; ++id) {
        const auto& sig = ts_.signals[id];
        ir::ExprPtr root;
        if (sig.kind == ir::SignalKind::Wire)
            root = sig.def;
        else if (sig.kind == ir::SignalKind::State)
            root = sig.init;
        if (!root)
            continue;

        std::vector<ir::SignalId> deps;
        std::unordered_set<const ir::Expr*> visited;
        collectExprVars(root, deps, visited);

        // Deduplicate outgoing edges and check bit-slice acyclicity for BV wire self-edges.
        std::unordered_set<ir::SignalId> seen;
        for (ir::SignalId v : deps) {
            if (v >= n || !seen.insert(v).second)
                continue;
            if (v == id && sig.kind == ir::SignalKind::Wire) {
                if (!hasBitLevelSelfLoop(sig, id))
                    continue;
            }
            adj[id].push_back(v);
        }
    }

    std::vector<uint8_t> color(n, 0);
    std::vector<ir::SignalId> stack;
    std::function<void(ir::SignalId)> dfs = [&](ir::SignalId u) {
        color[u] = 1;
        stack.push_back(u);
        for (ir::SignalId v : adj[u]) {
            if (color[v] == 1) {
                std::string cycleStr;
                bool inCycle = false;
                for (ir::SignalId s : stack) {
                    if (s == v)
                        inCycle = true;
                    if (inCycle) {
                        if (!cycleStr.empty())
                            cycleStr += " -> ";
                        cycleStr += ts_.signals[s].name;
                    }
                }
                cycleStr += " -> " + ts_.signals[v].name;
                const char* kindLabel =
                    (ts_.signals[v].kind == ir::SignalKind::State) ? "cyclic initial value"
                                                                   : "combinational loop";
                throw ConvertError(std::string(kindLabel) + " detected: " + cycleStr);
            }
            if (color[v] == 0)
                dfs(v);
        }
        stack.pop_back();
        color[u] = 2;
    };

    for (ir::SignalId id = 0; id < n; ++id) {
        if (color[id] == 0 && !adj[id].empty())
            dfs(id);
    }
}

void ConvertContext::finalizeAndValidate() {
    finalizing_ = true;
    bindUndrivenBits();
    finalizeInitializers();
    applyAsyncResets();
    validateClocks();
    validateCombinationalLoops();
    if (multiClock())
        lowerClockRegions(ts_, regions_);
    makePropertyNamesUnique();
}

void ConvertContext::bindUndrivenBits() {
    const size_t count = driverInfos_.size(); // unknowns created below are not revisited
    for (ir::SignalId id = 0; id < count; ++id) {
        const std::vector<bool> driven = driverInfos_[id].drivenWireBits;
        if (driverInfos_[id].hasWholeWireDriver || !anyBitDriven(driven))
            continue;
        const uint32_t width = ts_.signals[id].sort.width;
        ir::ExprPtr unknown;
        std::string ranges;
        for (uint32_t lo = 0; lo < width; ++lo) {
            if (driven[lo])
                continue;
            uint32_t hi = lo;
            while (hi + 1 < width && !driven[hi + 1])
                ++hi;
            if (!unknown) {
                unknown = ts_.ref(ts_.addSignal({
                    .name = "__undriven_" + ts_.signals[id].name,
                    .sort = ir::Sort::bv(width),
                    .kind = ir::SignalKind::Input,
                    .location = driverInfos_[id].wireDriverLoc,
                }));
                driverInfos_.resize(ts_.signals.size());
            }
            ts_.signals[id].def = TypeConverter::replaceSlice(ts_.signals[id].def, width, hi, lo,
                                                              ir::mkExtract(unknown, hi, lo));
            ranges += (ranges.empty() ? "" : ", ") +
                      (hi == lo ? "[" + std::to_string(lo) + "]"
                                : "[" + std::to_string(hi) + ":" + std::to_string(lo) + "]");
            lo = hi;
        }
        if (unknown) {
            addWarning("bits " + ranges + " of '" + ts_.signals[id].name +
                       "' have no driver and are modelled as arbitrary values each " + stepName());
        }
    }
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

ir::ExprPtr ConvertContext::prunableUnknown(const std::string& name, const ir::Sort& sort,
                                            const std::string& loc, std::string warning) {
    const auto id = ts_.addSignal({
        .name = "__x_" + std::to_string(unknownCounter_++) + "_" + name,
        .sort = sort,
        .kind = ir::SignalKind::Input,
        .location = loc,
    });
    driverInfos_.resize(ts_.signals.size());
    locals_.push_back({id, std::move(warning)});
    return ts_.ref(id);
}

ir::ExprPtr ConvertContext::uninitializedLocal(const ast::Symbol& var, const AggregatePath& path,
                                               const ir::Sort& sort) {
    const std::string name = std::string(var.name) + path.str();
    const std::string loc = locString(var.location);
    return prunableUnknown(name, sort, loc,
                           "local variable '" + name + "'" + formatLocSuffix(loc) +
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
    const auto id = registerSignal(EnvKey{&var, path},
                                   {
                                       .name = scopePrefix_ + block + std::string(var.name) +
                                               path.str(),
                                       .sort = sort,
                                       .kind = ir::SignalKind::Input,
                                       .location = locString(var.location),
                                   });
    locals_.push_back({id, {}});
    return id;
}

void ConvertContext::pruneLocals(ir::TransitionSystem& ts) const {
    if (locals_.empty())
        return;
    std::vector<bool> isLocal(ts.signals.size(), false);
    for (const auto& local : locals_)
        isLocal[local.id] = true;

    std::vector<bool> keep(ts.signals.size(), false);
    std::vector<ir::SignalId> work;
    std::unordered_set<const ir::Expr*> visited;
    for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
        if (!isLocal[id])
            work.push_back(id);
    }
    for (const auto& p : ts.properties) {
        collectExprVars(p.cond, work, visited);
        collectExprVars(p.enable, work, visited);
        collectExprVars(p.antecedent, work, visited);
    }
    while (!work.empty()) {
        const ir::SignalId id = work.back();
        work.pop_back();
        if (keep[id])
            continue;
        keep[id] = true;
        collectExprVars(ts.signals[id].def, work, visited);
        collectExprVars(ts.signals[id].next, work, visited);
        collectExprVars(ts.signals[id].init, work, visited);
    }
    std::unordered_set<std::string> issued;
    for (const auto& local : locals_) {
        if (keep[local.id] && !local.warning.empty() && issued.insert(local.warning).second)
            ts.warnings.push_back(local.warning);
    }
    ir::keepSignals(ts, keep);
}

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
    driverInfos_.resize(ts_.signals.size());
    if (auto* region = currentRegion()) {
        region->monitors.push_back(id);
        if (prefix == "seq" || prefix == "win")
            region->obligations.push_back(id);
    } else if (multiClock() && !finalizing_) {
        throw ConvertError("sampled value function outside a clocked block or assertion is not "
                           "supported in multi-clock mode");
    }
    return id;
}

ir::SignalId ConvertContext::synthesizeUnknown(const ir::Sort& sort, const std::string& loc) {
    auto id = ts_.addSignal({
        .name = "__x_" + std::to_string(unknownCounter_++),
        .sort = sort,
        .kind = ir::SignalKind::Input,
        .location = loc,
    });
    driverInfos_.resize(ts_.signals.size());

    std::string msg = "X/Z literal" + formatLocSuffix(loc) +
                      " is modelled as an arbitrary value each " + stepName() +
                      " (sound for assertions; a cover that depends on it may not be reachable in simulation)";
    if (std::find(ts_.warnings.begin(), ts_.warnings.end(), msg) == ts_.warnings.end())
        addWarning(std::move(msg));
    return id;
}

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
    if (auto* region = currentRegion())
        region->properties.push_back(ts_.properties.size() - 1);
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
                                                         const AggregatePath& path) const {
    EnvKey cur{sym, path};
    // Guard against cyclic aliases with a small hop cap.
    for (uint32_t hop = 0; hop < 64; ++hop) {
        auto it = inOutAliasMap_.find(cur.root);
        if (it == inOutAliasMap_.end())
            break;
        cur.root = it->second.root;
        cur.path = it->second.path.concat(cur.path);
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
