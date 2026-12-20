// SPDX-License-Identifier: MIT
// Shared mutable context for the AST -> TransitionSystem conversion passes.
#pragma once

#include "aggregate_path.hpp"
#include "convert.hpp"
#include "ir.hpp"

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

    /// RAII scope guard for tracking max `$past` / sampled-value tick depth within a single SVA
    /// simple expression (1 for `$rose`/`$fell`/`$stable`/`$changed`/`$past(x)`, N for `$past(x, N)`).
    class PastScope {
    public:
        explicit PastScope(ConvertContext& ctx) : ctx_(ctx), prev_(ctx.activePastTicks()) {
            ctx_.setActivePastTicks(0);
        }
        ~PastScope() { ctx_.setActivePastTicks(prev_); }

        PastScope(const PastScope&) = delete;
        PastScope& operator=(const PastScope&) = delete;

        uint32_t pastTicks() const { return ctx_.activePastTicks(); }
        bool usedPast() const { return ctx_.activePastTicks() > 0; }

    private:
        ConvertContext& ctx_;
        uint32_t prev_;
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

    explicit ConvertContext(Design& design, ConvertOptions options = {});

    const ConvertOptions& options() const { return options_; }
    void configureReset();
    std::optional<ir::SignalId> resetSignal() const { return resetSigId_; }
    bool resetActiveLow() const { return options_.reset && options_.reset->activeLow; }

    /// Follows pure pass-through Wire aliases (e.g. child port `u_ch.clk -> clk`).
    ir::SignalId resolveWireAlias(ir::SignalId id) const;

    /// Validates a clock timing control: requires a single posedge clock across the design.
    void validateClockEvent(const slang::ast::SignalEventControl& ev);
    void validateClockEvent(const slang::ast::TimingControl& timing);

    ir::TransitionSystem& ts() { return ts_; }
    const ir::TransitionSystem& ts() const { return ts_; }
    ir::TransitionSystem takeTransitionSystem() { return std::move(ts_); }
    const slang::ast::InstanceSymbol& topInstance() const;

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

    void bindWireDriver(ir::SignalId id, const ir::ExprPtr& rhs);
    void bindWireSliceDriver(ir::SignalId id, uint32_t hi, uint32_t lo, const ir::ExprPtr& rhs);
    void bindStateInit(ir::SignalId id, const ir::ExprPtr& val);
    void bindStateNext(ir::SignalId id, const ir::ExprPtr& val);

    ir::SignalId synthesizeMonitor(const std::string& prefix, const ir::Sort& sort,
                                   const ir::ExprPtr& init, const ir::ExprPtr& next);

    std::string nextPropertyName(ir::Property::Kind kind, bool concurrent,
                                 const std::string& label);
    void addProperty(ir::Property prop);

    void markUsedPast(uint32_t ticks = 1) {
        if (ticks > activePastTicks_)
            activePastTicks_ = ticks;
    }
    uint32_t activePastTicks() const { return activePastTicks_; }
    void setActivePastTicks(uint32_t ticks) { activePastTicks_ = ticks; }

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
    Design& design_;
    const slang::SourceManager& sm_;
    ConvertOptions options_;
    ir::TransitionSystem ts_;
    std::unordered_map<EnvKey, ir::SignalId, EnvKeyHash> symToSig_;
    std::unordered_map<ir::SignalId, std::vector<bool>> drivenSlices_;
    std::optional<ir::SignalId> resetSigId_;
    std::optional<ir::SignalId> clockSigId_;
    std::unordered_map<const slang::ast::Symbol*, uint32_t> dynArraySizes_;
    std::unordered_map<const slang::ast::Symbol*, EnvKey> inOutAliasMap_;
    std::vector<std::pair<const slang::ast::Symbol*, EnvKey>> inOutAliasList_;
    std::unordered_map<EnvKey, size_t, EnvKeyHash> netDriverIdx_;
    std::vector<NetDriverGroup> netDrivers_;
    uint32_t propCounter_ = 0;
    uint32_t monCounter_ = 0;
    uint32_t activePastTicks_ = 0;
    ir::ExprPtr activeLValue_;
};

} // namespace formalrnm::frontend
