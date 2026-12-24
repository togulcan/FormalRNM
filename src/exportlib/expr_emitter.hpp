// SPDX-License-Identifier: MIT
//
// Translation of IR expressions to SMT-LIB2 terms.
#pragma once

#include "smtlib_text.hpp"
#include "transition_system.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace formalrnm::smt {

/// Emits expressions of one scope (a cycle, a transition system, or a Horn clause).
///
/// Subexpressions that are used more than once get a name, so the output stays linear in the size
/// of the expression DAG. Names are introduced by global `define-fun` commands, or by nested `let`
/// binders where a definition must stay inside a clause (see `Sharing`).
///
/// Operators whose result is arbitrary for some inputs (such as division by zero) and the
/// real-to-integer conversions need auxiliary variables and constraints on them; the caller must
/// declare `auxDecls()` and assert `auxConstraints()`.
class ExprEmitter {
public:
    enum class Sharing : uint8_t { DefineFun, Let };

    struct VarDecl {
        std::string name;
        std::string sort;
    };
    struct FunDef {
        std::string name;
        std::string sort;
        std::string body;
    };

    using VarLookupFn = std::function<std::string(ir::SignalId)>;
    using WireLookupFn = std::function<ir::ExprPtr(ir::SignalId)>;

    /// `suffix` is appended to all generated names.
    ExprEmitter(const ir::TransitionSystem& ts, SymbolAllocator& syms, VarLookupFn varLookup,
                Sharing sharing, std::string suffix);

    /// Counts the uses of all subexpressions. Must be called for every expression that will be
    /// emitted, before the first one is, so that shared nodes are known.
    void registerRoot(const ir::ExprPtr& root);
    /// Registers the expressions of a property. The antecedent matters for covers only.
    void registerProperty(const ir::Property& prop, bool withAntecedent);

    /// Appends a named definition, in order with the generated ones.
    void addNamedDef(std::string name, std::string sort, std::string body);

    /// Wires for which `fn` returns a definition are expanded in place (`Sharing::Let` only).
    void setInlineWireLookup(WireLookupFn fn) { inlineWireLookup_ = std::move(fn); }

    /// The value as a bit-vector or real term.
    std::string emit(const ir::ExprPtr& e);
    /// The truth value as a `Bool` term; avoids the detour over one-bit vectors.
    std::string emitBool(const ir::ExprPtr& e);

    std::string emitPropertyHolds(const ir::Property& prop);
    std::string emitPropertyViolation(const ir::Property& prop);
    std::string emitCoverHit(const ir::Property& prop);

    /// Wraps `body` in the `let` binders of all shared subexpressions emitted so far.
    std::string wrapWithLets(std::string body) const;

    const std::vector<VarDecl>& auxDecls() const { return auxDecls_; }
    const std::vector<FunDef>& helperDefs() const { return defs_; }
    const std::vector<std::string>& auxConstraints() const { return auxConstraints_; }
    const std::unordered_set<ir::SignalId>& usedSignals() const { return usedSignals_; }

private:
    /// A binding may refer to bindings of lower levels only.
    struct LetBinding {
        std::string name;
        std::string expr;
        uint32_t level = 0;
    };

    /// Real-to-integer conversions with the same operand share one integer variable.
    struct BridgeKey {
        ir::Op op;
        std::string argTerm;
        bool operator==(const BridgeKey&) const = default;
    };
    struct BridgeKeyHash {
        size_t operator()(const BridgeKey& k) const noexcept;
    };
    struct CachedBridge {
        std::string intSymbol;
        uint32_t widestWidth = 0;
        std::string widestBv;
    };

    /// The text of an expression. It may contain names bound by `let`s up to `letLevel`, so its
    /// own binder must be nested deeper, also when the text is used again.
    struct Emitted {
        std::string text;
        uint32_t letLevel = 0;
    };
    using Memo = std::unordered_map<const ir::Expr*, Emitted>;

    const std::string& reuse(const Emitted& emitted);
    bool isShared(const ir::ExprPtr& e) const;
    /// Emits a node with `emitRaw` and names the result if the node is shared.
    template <typename EmitRaw>
    Emitted emitShared(const ir::ExprPtr& e, const char* namePrefix, const std::string& sort,
                           EmitRaw&& emitRaw);

    std::string emitUncached(const ir::ExprPtr& e);
    std::string emitVar(const ir::ExprPtr& e);
    std::string emitInlineWire(ir::SignalId id, const ir::ExprPtr& def);
    std::string emitUnary(const char* op, const ir::ExprPtr& e);
    std::string emitBinary(const char* op, const ir::ExprPtr& e);
    std::string emitDivision(const ir::ExprPtr& e);
    std::string emitShift(const ir::ExprPtr& e);
    std::string emitRedXor(const ir::ExprPtr& e);
    std::string emitConcat(const ir::ExprPtr& e);
    std::string emitIntToReal(const ir::ExprPtr& e);
    std::string emitRealToInt(const ir::ExprPtr& e);
    std::string emitNativeBool(const ir::ExprPtr& e);
    std::string emitCompare(const ir::ExprPtr& e);

    std::string nextAuxSuffix() { return std::to_string(auxCounter_++) + suffix_; }
    std::string declareAux(const std::string& name, std::string sort);
    void constrainRealToInt(ir::Op op, const std::string& real, const std::string& intSymbol);
    std::string intToBV(const std::string& intSymbol, uint32_t width);

    const ir::TransitionSystem& ts_;
    SymbolAllocator& syms_;
    VarLookupFn varLookup_;
    WireLookupFn inlineWireLookup_;
    Sharing sharing_;
    std::string suffix_;

    std::unordered_map<const ir::Expr*, uint32_t> refCounts_;
    Memo memo_;
    Memo boolMemo_;
    std::unordered_map<ir::SignalId, Emitted> wireMemo_;
    std::unordered_map<BridgeKey, CachedBridge, BridgeKeyHash> bridgeMemo_;

    std::vector<VarDecl> auxDecls_;
    std::vector<FunDef> defs_;
    std::vector<LetBinding> lets_;
    std::vector<std::string> auxConstraints_;
    std::unordered_set<ir::SignalId> usedSignals_;

    uint64_t helperCounter_ = 0;
    uint64_t auxCounter_ = 0;
    uint32_t curMaxLetLevel_ = 0; ///< Highest `let` level used by the term being emitted.
};

} // namespace formalrnm::smt
