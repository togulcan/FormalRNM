// SPDX-License-Identifier: MIT
// Shared mutable context for the AST -> TransitionSystem conversion passes.
#pragma once

#include "aggregate_path.hpp"
#include "convert.hpp"
#include "ir.hpp"
#include "multi_clock.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slang {
class SourceLocation;
class SourceManager;
} // namespace slang
namespace slang::ast {
class Expression;
class InstanceSymbol;
class RangeSelectExpression;
class Scope;
class SignalEventControl;
class Symbol;
class TimingControl;
class Type;
} // namespace slang::ast

namespace formalrnm {
class Design;
} // namespace formalrnm

namespace formalrnm::frontend {

class ConvertContext {
public:
    struct EnvKey {
        const slang::ast::Symbol* root = nullptr;
        AggregatePath path; ///< Empty for scalars; structured field/index steps for aggregates.

        bool operator==(const EnvKey&) const = default;
    };

    struct EnvKeyHash {
        size_t operator()(const EnvKey& k) const noexcept {
            size_t h1 = std::hash<const slang::ast::Symbol*>{}(k.root);
            size_t h2 = AggregatePathHash{}(k.path);
            return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
        }
    };

    using Env = std::unordered_map<EnvKey, ir::ExprPtr, EnvKeyHash>;
    using LeafValueList = std::vector<std::pair<AggregatePath, ir::ExprPtr>>;

    /// Accumulated continuous drivers targeting a canonical net (or net array element).
    struct NetDriverGroup {
        EnvKey canonicalTarget;
        const slang::ast::Type* valueType = nullptr;
        std::vector<LeafValueList> drivers;
    };

    struct GatedPastReq {
        uint32_t ticks = 0;
        ir::ExprPtr gate;
    };

    struct PastReqs {
        uint32_t ticks = 0;
        std::vector<GatedPastReq> gated;

        bool empty() const { return ticks == 0 && gated.empty(); }

        void merge(const PastReqs& o) {
            if (o.ticks > ticks)
                ticks = o.ticks;
            gated.insert(gated.end(), o.gated.begin(), o.gated.end());
        }
    };

    /// RAII scope guard binding the concrete element count of a dynamic array formal parameter.
    class DynamicArrayScope {
    public:
        DynamicArrayScope(ConvertContext& ctx, const slang::ast::Symbol* sym, uint32_t size) :
            ctx_(ctx), sym_(sym), prev_(ctx.findDynamicArraySize(sym)) {
            ctx_.setDynamicArraySize(sym_, size);
        }
        ~DynamicArrayScope() {
            if (prev_)
                ctx_.setDynamicArraySize(sym_, *prev_);
            else
                ctx_.eraseDynamicArraySize(sym_);
        }

        DynamicArrayScope(const DynamicArrayScope&) = delete;
        DynamicArrayScope& operator=(const DynamicArrayScope&) = delete;

    private:
        ConvertContext& ctx_;
        const slang::ast::Symbol* sym_;
        std::optional<uint32_t> prev_;
    };

    /// RAII scope guard for tracking max `$past` / sampled-value tick depth (both ungated
    /// and gated `$past(x, N, gating)`) within a single SVA simple expression.
    class PastScope {
    public:
        explicit PastScope(ConvertContext& ctx) :
            ctx_(ctx), prev_(ctx.activePastReqs()) {
            ctx_.setActivePastReqs({});
        }
        ~PastScope() { ctx_.setActivePastReqs(std::move(prev_)); }

        PastScope(const PastScope&) = delete;
        PastScope& operator=(const PastScope&) = delete;

        const PastReqs& pastReqs() const { return ctx_.activePastReqs(); }
        uint32_t pastTicks() const { return ctx_.activePastReqs().ticks; }
        bool usedPast() const { return !ctx_.activePastReqs().empty(); }

    private:
        ConvertContext& ctx_;
        PastReqs prev_;
    };

    /// RAII scope guard binding the active LHS value for slang's `LValueReferenceExpression`
    /// inside compound assignments (`+=`, `-=`, etc.).
    class LValueScope {
    public:
        LValueScope(ConvertContext& ctx, ir::ExprPtr val) :
            ctx_(ctx), prev_(ctx.activeLValue()) {
            ctx_.setActiveLValue(std::move(val));
        }
        ~LValueScope() { ctx_.setActiveLValue(std::move(prev_)); }

        LValueScope(const LValueScope&) = delete;
        LValueScope& operator=(const LValueScope&) = delete;

    private:
        ConvertContext& ctx_;
        ir::ExprPtr prev_;
    };

    /// RAII scope: monitors, registers and properties created inside belong to one clock region
    /// (multi-clock mode only; a no-op otherwise).
    class RegionScope {
    public:
        RegionScope(ConvertContext& ctx, bool isProperty, std::string location);
        ~RegionScope() { ctx_.currentRegion_ = prev_; }

        RegionScope(const RegionScope&) = delete;
        RegionScope& operator=(const RegionScope&) = delete;

    private:
        ConvertContext& ctx_;
        std::optional<size_t> prev_;
    };

    /// RAII scope: the instance or generate scope being converted. Its prefix (`u_ch.g[1].`)
    /// qualifies the names of properties and local variables.
    class ScopeGuard {
    public:
        ScopeGuard(ConvertContext& ctx, const slang::ast::Scope& scope, std::string prefix) :
            ctx_(ctx), prevScope_(ctx.scope_), prevPrefix_(std::move(ctx.scopePrefix_)) {
            ctx_.scope_ = &scope;
            ctx_.scopePrefix_ = std::move(prefix);
        }
        ~ScopeGuard() {
            ctx_.scope_ = prevScope_;
            ctx_.scopePrefix_ = std::move(prevPrefix_);
        }

        ScopeGuard(const ScopeGuard&) = delete;
        ScopeGuard& operator=(const ScopeGuard&) = delete;

    private:
        ConvertContext& ctx_;
        const slang::ast::Scope* prevScope_;
        std::string prevPrefix_;
    };

    /// RAII scope: the condition under which the code being converted executes, for functions
    /// (and the immediate assertions in them) that are inlined at a call.
    class PathScope {
    public:
        PathScope(ConvertContext& ctx, ir::ExprPtr cond) : ctx_(ctx), prev_(ctx.pathCond_) {
            ctx_.pathCond_ = std::move(cond);
        }
        ~PathScope() { ctx_.pathCond_ = std::move(prev_); }

        PathScope(const PathScope&) = delete;
        PathScope& operator=(const PathScope&) = delete;

    private:
        ConvertContext& ctx_;
        ir::ExprPtr prev_;
    };

    explicit ConvertContext(Design& design, ConvertOptions options = {});

    const std::string& scopePrefix() const { return scopePrefix_; }
    const ir::ExprPtr& pathCond() const { return pathCond_; }
    /// The `default disable iff` condition that applies in the current scope, if any.
    const slang::ast::Expression* defaultDisable() const;

    /// Rethrows `err`, adding the source location unless the message already names one.
    [[noreturn]] void rethrowWithLocation(const ConvertError& err, slang::SourceLocation loc) const;

    /// An arbitrary value, chosen anew in every cycle. It is dropped again if nothing depends on
    /// it after simplification; otherwise `warning` is issued.
    ir::ExprPtr prunableUnknown(const std::string& name, const ir::Sort& sort,
                                const std::string& loc, std::string warning);
    /// The value of a local variable that may be read before it is assigned.
    ir::ExprPtr uninitializedLocal(const slang::ast::Symbol& var, const AggregatePath& path,
                                   const ir::Sort& sort);
    /// Registers a static local variable of a clocked block, which keeps its value between
    /// executions exactly like a module-level variable.
    ir::SignalId registerPersistentLocal(const slang::ast::Symbol& var, const AggregatePath& path,
                                         const ir::Sort& sort);
    /// Removes local variables that nothing depends on from `ts` (converted by this context)
    /// and warns about uninitialized ones that remain.
    void pruneLocals(ir::TransitionSystem& ts) const;

    const ConvertOptions& options() const { return options_; }
    void configureReset();
    std::optional<ir::SignalId> resetSignal() const { return resetSigId_; }
    bool resetActiveLow() const { return options_.reset && options_.reset->activeLow; }

    /// Follows pure pass-through Wire aliases (e.g. child port `u_ch.clk -> clk`).
    ir::SignalId resolveWireAlias(ir::SignalId id) const { return resolveWireAlias(ts_, id); }
    static ir::SignalId resolveWireAlias(const ir::TransitionSystem& ts, ir::SignalId id);

    ir::TransitionSystem& ts() { return ts_; }
    const ir::TransitionSystem& ts() const { return ts_; }
    ir::TransitionSystem takeTransitionSystem() { return std::move(ts_); }
    const slang::ast::InstanceSymbol& topInstance() const;

    void addWarning(std::string msg);

    std::string locString(slang::SourceLocation loc) const;
    std::optional<int64_t> evalConstInt(const slang::ast::Expression& expr) const;
    std::pair<uint32_t, uint32_t> evalRangeBounds(const slang::ast::RangeSelectExpression& sel) const;
    std::pair<uint32_t, uint32_t> evalRangeBoundsFromInts(
        const slang::ast::RangeSelectExpression& sel, int64_t lVal, int64_t rVal) const;

    ir::SignalId registerSignal(EnvKey key, ir::Signal sig);
    ir::SignalId registerSignal(const slang::ast::Symbol* sym, ir::Signal sig);
    std::optional<ir::SignalId> findSignal(const EnvKey& key) const;
    std::optional<ir::SignalId> findSignal(const slang::ast::Symbol* sym) const;
    ir::ExprPtr readSymbol(const slang::ast::Symbol& sym, const Env& blockingEnv,
                           const AggregatePath& path = {}) const;

    void bindWireDriver(ir::SignalId id, const ir::ExprPtr& rhs, const std::string& loc = {});
    /// True if the wire's definition depends combinationally on its own value.
    bool hasWireSelfLoop(ir::SignalId id) const;
    void bindWireSliceDriver(ir::SignalId id, uint32_t hi, uint32_t lo, const ir::ExprPtr& rhs,
                             const std::string& loc = {});
    void bindStateNext(ir::SignalId id, const ir::ExprPtr& val, const std::string& loc = {});
    void bindResetInit(ir::SignalId id, const ir::ExprPtr& val, const std::string& loc = {});
    /// Records that an asynchronous reset forces register `id` to `val` while `active` holds.
    void bindAsyncReset(ir::SignalId id, const ir::ExprPtr& active, const ir::ExprPtr& val);
    void bindExplicitInit(ir::SignalId id, const ir::ExprPtr& val, bool fromVarDecl,
                          const std::string& loc = {});

    ir::SignalId validateClockSignalEvent(const slang::ast::SignalEventControl& ev,
                                          bool& isPosEdge) const;
    void recordSingleClockEvent(const slang::ast::TimingControl& timing);
    bool multiClock() const { return options_.multiClock; }
    std::string stepName() const { return multiClock() ? "tick" : "cycle"; }
    /// Multi-clock mode: resolves one sensitivity-list entry (edge or level-sensitive).
    ClockEvent resolveEvent(const slang::ast::SignalEventControl& ev) const;
    void setRegionEvents(std::vector<ClockEvent> events);
    /// Gives a concurrent assertion without its own clock the one of the enclosing block.
    void inheritRegionEvents();
    /// Turns `disable iff` into a signal that is observed at every tick, not sampled.
    ir::ExprPtr registerRegionDisable(const ir::ExprPtr& cond);
    /// Drops properties added after `count` (used when a branch is converted speculatively).
    void truncateProperties(size_t count);
    void recordClockUse(ir::SignalId sigId, bool isPosEdge, std::string location);

    /// Marks the aliases of the global clock in the simplified `ts` (converted by this context).
    /// If the design reads the clock as data, it warns and removes the mark instead.
    static void markClock(ir::TransitionSystem& ts);

    /// Pass 4: resolve deferred initializers independent of source order, validate
    /// single global clock domain/edge, and reject combinational/init loops.
    void finalizeAndValidate();

    ir::SignalId synthesizeMonitor(const std::string& prefix, const ir::Sort& sort,
                                   const ir::ExprPtr& init, const ir::ExprPtr& next);

    /// Creates a fresh `Input` modelling an unknown (X/Z) value that may differ every cycle.
    ir::SignalId synthesizeUnknown(const ir::Sort& sort, const std::string& loc);

    std::string nextPropertyName(ir::Property::Kind kind, bool concurrent,
                                 const std::string& label);
    void addProperty(ir::Property prop);

    void markUsedPast(uint32_t ticks = 1) {
        if (ticks > activePastReqs_.ticks)
            activePastReqs_.ticks = ticks;
    }
    void markUsedGatedPast(uint32_t ticks, ir::ExprPtr gate) {
        activePastReqs_.gated.push_back({ticks, std::move(gate)});
    }
    const PastReqs& activePastReqs() const { return activePastReqs_; }
    void setActivePastReqs(PastReqs reqs) { activePastReqs_ = std::move(reqs); }

    const ir::ExprPtr& activeLValue() const { return activeLValue_; }
    void setActiveLValue(ir::ExprPtr val) { activeLValue_ = std::move(val); }

    std::optional<uint32_t> findDynamicArraySize(const slang::ast::Symbol* sym) const;
    void setDynamicArraySize(const slang::ast::Symbol* sym, uint32_t size);
    void eraseDynamicArraySize(const slang::ast::Symbol* sym);

    void recordInOutAlias(const slang::ast::Symbol* childPortSym, const EnvKey& parentTarget);
    EnvKey resolveInOutAlias(const slang::ast::Symbol* sym, const AggregatePath& path) const;
    const std::vector<std::pair<const slang::ast::Symbol*, EnvKey>>& inOutAliases() const {
        return inOutAliasList_;
    }

    void addNetDriver(const EnvKey& canonicalTarget, const slang::ast::Type& valueType,
                      LeafValueList values);
    const std::vector<NetDriverGroup>& netDrivers() const { return netDrivers_; }

private:
    struct SignalDriverInfo {
        bool hasWholeWireDriver = false;
        std::vector<bool> drivenWireBits;
        bool hasStateNextDriver = false;
        bool hasResetInit = false;
        bool hasVarInit = false;
        bool hasInitialBlockInit = false;
        ir::ExprPtr resetInit;
        ir::ExprPtr explicitInit;
        std::string wireDriverLoc;
        std::string stateDriverLoc;
        std::string initLoc;
    };

    struct ClockUse {
        ir::SignalId sigId = 0;
        bool isPosEdge = true;
        std::string location;
    };

    struct LocalSignal {
        ir::SignalId id = 0;
        std::string warning; ///< Issued if the signal turns out to matter.
    };

    void bindUndrivenBits();
    void makePropertyNamesUnique();

    ClockRegion* currentRegion() {
        return currentRegion_ ? &regions_[*currentRegion_] : nullptr;
    }

    SignalDriverInfo& driverInfo(ir::SignalId id);
    static bool anyBitDriven(const std::vector<bool>& bits);
    ir::SignalId resolveCanonicalClockSignal(ir::SignalId id) const;
    void finalizeInitializers();
    void applyAsyncResets();
    void validateClocks();
    void validateCombinationalLoops() const;

    Design& design_;
    const slang::SourceManager& sm_;
    ConvertOptions options_;
    ir::TransitionSystem ts_;
    std::vector<SignalDriverInfo> driverInfos_;
    std::vector<ClockUse> clockUses_;
    std::vector<AsyncReset> asyncResets_;
    std::vector<ClockRegion> regions_;
    std::vector<std::optional<size_t>> regionParents_;
    std::optional<size_t> currentRegion_;
    std::unordered_map<EnvKey, ir::SignalId, EnvKeyHash> symToSig_;
    std::optional<ir::SignalId> resetSigId_;
    std::unordered_map<const slang::ast::Symbol*, uint32_t> dynArraySizes_;
    std::unordered_map<const slang::ast::Symbol*, EnvKey> inOutAliasMap_;
    std::vector<std::pair<const slang::ast::Symbol*, EnvKey>> inOutAliasList_;
    std::unordered_map<EnvKey, size_t, EnvKeyHash> netDriverIdx_;
    std::vector<NetDriverGroup> netDrivers_;
    const slang::ast::Scope* scope_ = nullptr;
    std::string scopePrefix_;
    ir::ExprPtr pathCond_ = ir::mkTrue();
    std::vector<LocalSignal> locals_;
    uint32_t propCounter_ = 0;
    uint32_t monCounter_ = 0;
    uint32_t unknownCounter_ = 0;
    bool finalizing_ = false;
    PastReqs activePastReqs_;
    ir::ExprPtr activeLValue_;
};

} // namespace formalrnm::frontend
