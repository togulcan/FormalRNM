// SPDX-License-Identifier: MIT
// Shared mutable context for the AST -> TransitionSystem conversion passes.
#pragma once

#include "clock_tracker.hpp"
#include "convert.hpp"
#include "delay_schedule.hpp"
#include "diagnostics.hpp"
#include "env.hpp"
#include "ir.hpp"
#include "local_signals.hpp"
#include "net_drivers.hpp"
#include "scoped_value.hpp"
#include "signal_drivers.hpp"
#include "symbol_table.hpp"

#include <slang/text/SourceLocation.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace slang::ast {
class Expression;
class TimingControl;
class InstanceSymbol;
class RangeSelectExpression;
class Scope;
class Symbol;
} // namespace slang::ast

namespace formalrnm {
class Design;
} // namespace formalrnm

namespace formalrnm::frontend {

/// Owns the transition system under construction and the state that all converters share.
///
/// Each concern has its own class (see the accessors below). This class ties them together: it
/// creates generated signals, and it tracks where in the source the conversion currently is.
class ConvertContext {
public:
    using EnvKey = frontend::EnvKey;
    using EnvKeyHash = frontend::EnvKeyHash;
    using Env = frontend::Env;
    using LeafValueList = frontend::LeafValueList;

    /// History that the sampled value functions of an expression need, in clock ticks.
    struct PastReqs {
        struct Gated {
            uint32_t ticks = 0;
            ir::ExprPtr gate; ///< Only ticks in which the gate holds count.
        };

        uint32_t ticks = 0;
        std::vector<Gated> gated;

        bool empty() const { return ticks == 0 && gated.empty(); }

        void merge(const PastReqs& o) {
            if (o.ticks > ticks)
                ticks = o.ticks;
            gated.insert(gated.end(), o.gated.begin(), o.gated.end());
        }
    };

    explicit ConvertContext(Design& design, ConvertOptions options = {});

    const ConvertOptions& options() const { return options_; }
    const slang::ast::InstanceSymbol& topInstance() const;

    ir::TransitionSystem& ts() { return ts_; }
    const ir::TransitionSystem& ts() const { return ts_; }
    ir::TransitionSystem takeTransitionSystem() { return std::move(ts_); }

    // --- Concerns with a class of their own ---

    Diagnostics& diag() { return diag_; }
    const Diagnostics& diag() const { return diag_; }
    SymbolTable& symbols() { return symbols_; }
    const SymbolTable& symbols() const { return symbols_; }
    SignalDrivers& drivers() { return drivers_; }
    NetDrivers& nets() { return nets_; }
    ClockTracker& clocks() { return clocks_; }
    DelaySchedule& delays() { return delays_; }
    LocalSignals& locals() { return locals_; }

    /// Variables that only count loop iterations. They have no signal.
    void setLoopCounters(std::unordered_set<const slang::ast::Symbol*> counters) {
        loopCounters_ = std::move(counters);
    }
    bool isLoopCounter(const slang::ast::Symbol& sym) const { return loopCounters_.contains(&sym); }

    // Shorthands for what almost every converter needs.
    std::optional<ir::SignalId> findSignal(const EnvKey& key) const { return symbols_.find(key); }
    std::optional<ir::SignalId> findSignal(const slang::ast::Symbol* sym) const {
        return symbols_.find(sym);
    }
    ir::ExprPtr readSymbol(const slang::ast::Symbol& sym, const Env& env,
                           const AggregatePath& path = {}) const {
        return symbols_.read(sym, env, path);
    }
    std::string locString(slang::SourceLocation loc) const { return diag_.locString(loc); }
    /// Follows pure pass-through wires (e.g. child port `u_ch.clk -> clk`) to their source.
    ir::SignalId resolveWireAlias(ir::SignalId id) const;

    // --- Constant evaluation ---

    std::optional<int64_t> evalConstInt(const slang::ast::Expression& expr) const;
    /// The bits {hi, lo} that a range select denotes, given its two constant operands.
    static std::pair<uint32_t, uint32_t> evalRangeBounds(
        const slang::ast::RangeSelectExpression& sel, int64_t left, int64_t right);

    // --- Reset ---

    /// Looks up the reset signal named in the options. Call once all signals are registered.
    void configureReset();
    std::optional<ir::SignalId> resetSignal() const { return resetSigId_; }
    bool resetActiveLow() const { return options_.reset && options_.reset->activeLow; }

    // --- Registers ---

    void bindStateNext(ir::SignalId id, const ir::ExprPtr& val, const std::string& loc = {});
    /// Records that an asynchronous reset forces register `id` to `val` while `active` holds.
    void bindAsyncReset(ir::SignalId id, const ir::ExprPtr& active, const ir::ExprPtr& val);

    // --- Generated signals ---

    /// A register that observes the design for an assertion or a sampled value function.
    ir::SignalId synthesizeMonitor(const std::string& prefix, const ir::Sort& sort,
                                   const ir::ExprPtr& init, const ir::ExprPtr& next);
    /// A one-bit monitor for a pending evaluation attempt, which `disable iff` cancels.
    ir::SignalId synthesizeObligation(const std::string& prefix, const ir::ExprPtr& next);
    /// Turns `disable iff` into a signal that is observed at every tick, not sampled.
    ir::ExprPtr registerRegionDisable(const ir::ExprPtr& cond);

    /// Creates a fresh `Input` modelling an unknown (X/Z) value that may differ every cycle.
    ir::SignalId synthesizeUnknown(const ir::Sort& sort, const std::string& loc);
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

    // --- Properties ---

    std::string nextPropertyName(ir::Property::Kind kind, bool concurrent,
                                 const std::string& label);
    void addProperty(ir::Property prop);
    /// Limits a property to cycle 0. Unless it checks settled values, it reads those that hold
    /// before non-blocking assignments at time 0 take effect.
    void checkOnlyAtStart(size_t property, bool isSettled);
    /// Drops properties added after `count` (used when a branch is converted speculatively).
    void truncateProperties(size_t count);

    // --- Current position in the source ---

    const std::string& scopePrefix() const { return scopePrefix_; }
    /// The `default disable iff` condition that applies in the current scope, if any.
    const slang::ast::Expression* defaultDisable() const;
    /// The event of the `default clocking` block that applies in the current scope, if any.
    const slang::ast::TimingControl* defaultClocking() const;
    const ir::ExprPtr& pathCond() const { return pathCond_; }
    const ir::ExprPtr& activeLValue() const { return activeLValue_; }
    std::optional<uint32_t> findDynamicArraySize(const slang::ast::Symbol* sym) const;

    void markUsedPast(uint32_t ticks = 1);
    void markUsedGatedPast(uint32_t ticks, ir::ExprPtr gate);

    /// Pass 4: resolve deferred initializers independent of source order, validate
    /// single global clock domain/edge, and reject combinational/init loops.
    void finalizeAndValidate();

    /// RAII scope: the instance or generate scope being converted. Its prefix (`u_ch.g[1].`)
    /// qualifies the names of properties and local variables.
    class ScopeGuard {
    public:
        ScopeGuard(ConvertContext& ctx, const slang::ast::Scope& scope, std::string prefix) :
            scope_(ctx.scope_, &scope), prefix_(ctx.scopePrefix_, std::move(prefix)) {}

    private:
        ScopedValue<const slang::ast::Scope*> scope_;
        ScopedValue<std::string> prefix_;
    };

    /// RAII scope: the condition under which the code being converted executes, for functions
    /// (and the immediate assertions in them) that are inlined at a call.
    class PathScope {
    public:
        PathScope(ConvertContext& ctx, ir::ExprPtr cond) : cond_(ctx.pathCond_, std::move(cond)) {}

    private:
        ScopedValue<ir::ExprPtr> cond_;
    };

    /// RAII scope: the value of slang's `LValueReferenceExpression` inside compound assignments
    /// (`+=`, `-=`, etc.).
    class LValueScope {
    public:
        LValueScope(ConvertContext& ctx, ir::ExprPtr val) :
            value_(ctx.activeLValue_, std::move(val)) {}

    private:
        ScopedValue<ir::ExprPtr> value_;
    };

    /// RAII scope: collects the history that one SVA simple expression needs.
    class PastScope {
    public:
        explicit PastScope(ConvertContext& ctx) : ctx_(ctx), prev_(ctx.activePastReqs_, {}) {}
        const PastReqs& pastReqs() const { return ctx_.activePastReqs_; }

    private:
        ConvertContext& ctx_;
        ScopedValue<PastReqs> prev_;
    };

    /// RAII scope: the element count of a formal argument that is a dynamic array.
    class DynamicArrayScope {
    public:
        DynamicArrayScope(ConvertContext& ctx, const slang::ast::Symbol* sym, uint32_t size) :
            size_(ctx.dynArraySizes_[sym], size) {}

    private:
        ScopedValue<std::optional<uint32_t>> size_;
    };

private:
    /// True in cycle 0 (tick 0 in multi-clock mode) only.
    ir::ExprPtr atStart();
    void applyAsyncResets();
    void makePropertyNamesUnique();

    Design& design_;
    ConvertOptions options_;
    ir::TransitionSystem ts_;
    Diagnostics diag_;
    SymbolTable symbols_;
    SignalDrivers drivers_;
    NetDrivers nets_;
    ClockTracker clocks_;
    DelaySchedule delays_; ///< Multi-clock mode only.
    LocalSignals locals_;
    std::unordered_set<const slang::ast::Symbol*> loopCounters_;

    std::vector<AsyncReset> asyncResets_; ///< Single-clock mode; otherwise part of the region.
    std::optional<ir::SignalId> resetSigId_;
    uint32_t propCounter_ = 0;
    uint32_t monCounter_ = 0;
    std::optional<ir::SignalId> atStart_;
    std::vector<size_t> startProperties_; ///< Properties that do not check settled values.
    uint32_t unknownCounter_ = 0;
    bool finalizing_ = false;

    const slang::ast::Scope* scope_ = nullptr;
    std::string scopePrefix_;
    ir::ExprPtr pathCond_ = ir::mkTrue();
    PastReqs activePastReqs_;
    ir::ExprPtr activeLValue_;
    std::unordered_map<const slang::ast::Symbol*, std::optional<uint32_t>> dynArraySizes_;
};

} // namespace formalrnm::frontend
