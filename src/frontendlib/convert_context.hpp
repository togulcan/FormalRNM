// SPDX-License-Identifier: MIT
// Shared mutable context for the AST -> TransitionSystem conversion passes.
#pragma once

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
class Symbol;
} // namespace slang::ast

namespace formalrnm {
class Design;
} // namespace formalrnm

namespace formalrnm::frontend {

class ConvertContext {
public:
    struct EnvKey {
        const slang::ast::Symbol* root = nullptr;
        std::string path; ///< "" for scalars; ".V", "[0]", "[0].V", etc. for aggregates.

        bool operator==(const EnvKey&) const = default;
    };

    struct EnvKeyHash {
        size_t operator()(const EnvKey& k) const noexcept {
            size_t h1 = std::hash<const slang::ast::Symbol*>{}(k.root);
            size_t h2 = std::hash<std::string>{}(k.path);
            return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
        }
    };

    using Env = std::unordered_map<EnvKey, ir::ExprPtr, EnvKeyHash>;
    using LeafValueList = std::vector<std::pair<std::string, ir::ExprPtr>>;

    /// RAII scope guard for tracking `$past` usage within a single SVA simple expression.
    class PastScope {
    public:
        explicit PastScope(ConvertContext& ctx) : ctx_(ctx), prev_(ctx.activeUsedPast()) {
            ctx_.setActiveUsedPast(false);
        }
        ~PastScope() { ctx_.setActiveUsedPast(prev_); }

        PastScope(const PastScope&) = delete;
        PastScope& operator=(const PastScope&) = delete;

        bool usedPast() const { return ctx_.activeUsedPast(); }

    private:
        ConvertContext& ctx_;
        bool prev_;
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

    explicit ConvertContext(Design& design);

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
                           const std::string& path = "") const;

    void bindWireDriver(ir::SignalId id, const ir::ExprPtr& rhs);
    void bindWireSliceDriver(ir::SignalId id, uint32_t hi, uint32_t lo, const ir::ExprPtr& rhs);
    void bindStateInit(ir::SignalId id, const ir::ExprPtr& val);
    void bindStateNext(ir::SignalId id, const ir::ExprPtr& val);

    ir::SignalId synthesizeMonitor(const std::string& prefix, const ir::Sort& sort,
                                   const ir::ExprPtr& init, const ir::ExprPtr& next);

    std::string nextPropertyName(ir::Property::Kind kind, bool concurrent,
                                 const std::string& label);
    void addProperty(ir::Property prop);

    void markUsedPast() { activeUsedPast_ = true; }
    bool activeUsedPast() const { return activeUsedPast_; }
    void setActiveUsedPast(bool used) { activeUsedPast_ = used; }

    const ir::ExprPtr& activeLValue() const { return activeLValue_; }
    void setActiveLValue(ir::ExprPtr val) { activeLValue_ = std::move(val); }

private:
    Design& design_;
    const slang::SourceManager& sm_;
    ir::TransitionSystem ts_;
    std::unordered_map<EnvKey, ir::SignalId, EnvKeyHash> symToSig_;
    uint32_t propCounter_ = 0;
    uint32_t monCounter_ = 0;
    bool activeUsedPast_ = false;
    ir::ExprPtr activeLValue_;
};

} // namespace formalrnm::frontend
