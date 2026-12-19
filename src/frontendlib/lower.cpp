// SPDX-License-Identifier: MIT
//
// Lowering pass: slang elaborated AST -> formalrnm::ir::TransitionSystem.

#include "lower.hpp"
#include "frontend.hpp"

#include <slang/ast/Compilation.h>
#include <slang/ast/EvalContext.h>
#include <slang/ast/Expression.h>
#include <slang/ast/Statement.h>
#include <slang/ast/TimingControl.h>
#include <slang/ast/expressions/AssertionExpr.h>
#include <slang/ast/expressions/AssignmentExpressions.h>
#include <slang/ast/expressions/CallExpression.h>
#include <slang/ast/expressions/ConversionExpression.h>
#include <slang/ast/expressions/LiteralExpressions.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/expressions/OperatorExpressions.h>
#include <slang/ast/expressions/SelectExpressions.h>
#include <slang/ast/statements/ConditionalStatements.h>
#include <slang/ast/statements/MiscStatements.h>
#include <slang/ast/symbols/BlockSymbols.h>
#include <slang/ast/symbols/InstanceSymbols.h>
#include <slang/ast/symbols/MemberSymbols.h>
#include <slang/ast/symbols/ParameterSymbols.h>
#include <slang/ast/symbols/PortSymbols.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/AllTypes.h>
#include <slang/ast/types/Type.h>
#include <slang/driver/Driver.h>
#include <slang/numeric/ConstantValue.h>
#include <slang/text/SourceManager.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace formalrnm {

namespace {

namespace ast = slang::ast;

// ---------------------------------------------------------------------------
// Helpers: exact decimal formatting & SVInt conversion
// ---------------------------------------------------------------------------

/// Converts a double into an exact, Z3-parseable decimal or rational string
/// using C++20 Ryu shortest round-trip formatting (no scientific notation).
std::string doubleToExactRealText(double v) {
    if (!std::isfinite(v))
        throw LowerError("non-finite floating-point constant is not supported");
    if (v == 0.0)
        return "0.0";

    char buf[64];
    auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), v);
    if (ec != std::errc{})
        throw LowerError("failed to format floating-point constant");

    std::string s(buf, ptr);
    // If scientific notation (e.g. "1.5e-05" or "-2e+06"), expand to exact decimal.
    auto ePos = s.find_first_of("eE");
    if (ePos == std::string::npos)
        return s;

    bool neg = false;
    size_t start = 0;
    if (s[0] == '-') {
        neg = true;
        start = 1;
    } else if (s[0] == '+') {
        start = 1;
    }

    std::string mant = s.substr(start, ePos - start);
    int exp = std::stoi(s.substr(ePos + 1));

    auto dotPos = mant.find('.');
    int fracDigits = 0;
    std::string digits;
    if (dotPos != std::string::npos) {
        fracDigits = static_cast<int>(mant.size() - dotPos - 1);
        digits = mant.substr(0, dotPos) + mant.substr(dotPos + 1);
    } else {
        digits = mant;
    }

    int decPos = static_cast<int>(digits.size()) - fracDigits + exp;
    std::string out = neg ? "-" : "";
    if (decPos <= 0) {
        out += "0.";
        out.append(static_cast<size_t>(-decPos), '0');
        out += digits;
    } else if (decPos >= static_cast<int>(digits.size())) {
        out += digits;
        out.append(static_cast<size_t>(decPos - static_cast<int>(digits.size())), '0');
    } else {
        out += digits.substr(0, static_cast<size_t>(decPos));
        out.push_back('.');
        out += digits.substr(static_cast<size_t>(decPos));
    }
    return out;
}

ir::ExprPtr svIntToIr(const slang::SVInt& sv) {
    uint32_t w = static_cast<uint32_t>(sv.getBitWidth());
    std::vector<bool> bits(w, false);
    for (uint32_t i = 0; i < w; ++i) {
        auto bit = sv[static_cast<int32_t>(i)];
        bits[i] = (bit.value == 1);
    }
    return ir::mkBV(std::move(bits), sv.isSigned());
}

ir::ExprPtr constantToIr(const slang::ConstantValue& cv) {
    if (cv.isReal())
        return ir::mkReal(doubleToExactRealText(static_cast<double>(cv.real())));
    if (cv.isShortReal())
        return ir::mkReal(doubleToExactRealText(static_cast<double>(cv.shortReal())));
    if (cv.isInteger())
        return svIntToIr(cv.integer());
    throw LowerError("unsupported constant value kind");
}

std::optional<ir::Sort> typeToSort(const ast::Type& ty) {
    if (ty.isFloating())
        return ir::Sort::real();
    if (ty.isIntegral())
        return ir::Sort::bv(static_cast<uint32_t>(ty.getBitWidth()), ty.isSigned());
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// AST -> TransitionSystem Lowerer
// ---------------------------------------------------------------------------

class AstLowerer {
public:
    explicit AstLowerer(Design& design) :
        design_(design), sm_(design.driver().sourceManager) {}

    ir::TransitionSystem run() {
        const auto& top = design_.top();
        ts_.top = std::string(top.name);

        // Pass 1: Flatten hierarchy and register all variables/nets.
        collectSignals(top, "", /*isTop=*/true);

        // Pass 2: Lower port connections, continuous assigns, procedural blocks, and properties.
        lowerInstance(top);

        return std::move(ts_);
    }

private:
    using Env = std::unordered_map<const ast::Symbol*, ir::ExprPtr>;

    // --- Diagnostics / locations --------------------------------------------

    std::string locString(slang::SourceLocation loc) const {
        if (!loc)
            return {};
        auto file = sm_.getFileName(loc);
        auto line = sm_.getLineNumber(loc);
        std::string base = std::filesystem::path(file).filename().string();
        return base + ":" + std::to_string(line);
    }

    // --- Sort coercion & slice helpers --------------------------------------

    ir::ExprPtr toBool(const ir::ExprPtr& e) {
        if (e->sort.isBV() && e->sort.width == 1)
            return e;
        if (e->sort.isReal())
            return ir::mkExpr(ir::Op::Ne, ir::Sort::boolean(), {e, ir::mkReal("0.0")});
        return ir::mkExpr(ir::Op::RedOr, ir::Sort::boolean(), {e});
    }

    ir::ExprPtr coerceSort(const ir::ExprPtr& e, const ir::Sort& target) {
        if (e->sort == target)
            return e;
        if (target.isReal()) {
            if (e->sort.isReal())
                return e;
            return ir::mkExpr(ir::Op::IntToReal, ir::Sort::real(), {e});
        }
        // Target is BitVec.
        if (e->sort.isReal())
            return ir::mkExpr(ir::Op::RealToIntRound, target, {e});

        // Fuse narrowing conversion directly into $rtoi / real2int so Z3 never
        // constructs a wide 32-bit int2bv only to immediately truncate it.
        if ((e->op == ir::Op::RealToIntTrunc || e->op == ir::Op::RealToIntRound) &&
            target.width <= e->sort.width) {
            return ir::mkExpr(e->op, target, e->args);
        }

        // BV -> BV: sign-extend if source is signed and widening; else zero-extend/truncate.
        ir::Op op = (e->sort.isSigned && target.width > e->sort.width) ? ir::Op::SExt : ir::Op::ZExt;
        return ir::mkExpr(op, target, {e});
    }

    ir::ExprPtr defaultZero(const ir::Sort& s) {
        return s.isReal() ? ir::mkReal("0.0") : ir::mkBV(0, s.width, s.isSigned);
    }

    /// Replaces bit slice [hi:lo] of `base` (width `totalW`) with `rhs`.
    ir::ExprPtr replaceSlice(const ir::ExprPtr& base, uint32_t totalW, uint32_t hi, uint32_t lo,
                             const ir::ExprPtr& rhs) {
        uint32_t sliceW = hi - lo + 1;
        ir::ExprPtr val = coerceSort(rhs, ir::Sort::bv(sliceW, false));
        if (lo == 0 && hi + 1 == totalW)
            return coerceSort(val, base->sort);

        std::vector<ir::ExprPtr> parts;
        if (hi + 1 < totalW)
            parts.push_back(ir::mkExtract(base, totalW - 1, hi + 1));
        parts.push_back(val);
        if (lo > 0)
            parts.push_back(ir::mkExtract(base, lo - 1, 0));

        ir::ExprPtr cat = ir::mkExpr(ir::Op::Concat, ir::Sort::bv(totalW, base->sort.isSigned),
                                     std::move(parts));
        return cat;
    }

    /// Evaluates a constant integer expression using slang's EvalContext.
    std::optional<int64_t> evalConstInt(const ast::Expression& expr) {
        ast::EvalContext ctx(design_.top());
        auto cv = expr.eval(ctx);
        if (!cv || !cv.isInteger())
            return std::nullopt;
        return cv.integer().as<int64_t>();
    }

    // --- Pass 1: Signal collection & hierarchy flattening -------------------

    void collectSignals(const ast::InstanceSymbol& inst, const std::string& prefix, bool isTop) {
        std::unordered_map<const ast::Symbol*, bool> topPortInternals;
        if (isTop) {
            for (const auto* portSym : inst.body.getPortList()) {
                if (portSym->kind == ast::SymbolKind::Port) {
                    const auto& port = portSym->as<ast::PortSymbol>();
                    if (port.internalSymbol)
                        topPortInternals[port.internalSymbol] = true;
                }
            }
        }
        collectScopeSignals(inst.body, prefix, topPortInternals);
    }

    void collectScopeSignals(const ast::Scope& scope, const std::string& prefix,
                             const std::unordered_map<const ast::Symbol*, bool>& topPorts) {
        for (const auto& member : scope.members()) {
            switch (member.kind) {
                case ast::SymbolKind::Variable:
                case ast::SymbolKind::Net: {
                    const auto& valSym = member.as<ast::ValueSymbol>();
                    auto sort = typeToSort(valSym.getType());
                    if (!sort)
                        continue;

                    std::string fullName = prefix + std::string(valSym.name);
                    bool isTopPort = topPorts.contains(&member);
                    auto id = ts_.addSignal({
                        .name = fullName,
                        .sort = *sort,
                        .kind = ir::SignalKind::Input,
                        .location = locString(member.location),
                        .isTopPort = isTopPort,
                    });
                    symToSig_[&member] = id;
                    break;
                }

                case ast::SymbolKind::Instance: {
                    const auto& child = member.as<ast::InstanceSymbol>();
                    std::string childPrefix = prefix + std::string(child.name) + ".";
                    collectSignals(child, childPrefix, /*isTop=*/false);
                    break;
                }

                case ast::SymbolKind::GenerateBlock: {
                    const auto& gen = member.as<ast::GenerateBlockSymbol>();
                    if (gen.isUninstantiated)
                        break;
                    std::string genPrefix = prefix;
                    if (!gen.isUnnamed && !gen.name.empty())
                        genPrefix += std::string(gen.name) + ".";
                    collectScopeSignals(gen, genPrefix, {});
                    break;
                }

                case ast::SymbolKind::GenerateBlockArray: {
                    const auto& arr = member.as<ast::GenerateBlockArraySymbol>();
                    for (size_t idx = 0; idx < arr.entries.size(); ++idx) {
                        const auto* entry = arr.entries[idx];
                        if (!entry || entry->isUninstantiated)
                            continue;
                        std::string elemPrefix = prefix + std::string(arr.name) + "[" +
                                                 std::to_string(idx) + "].";
                        collectScopeSignals(*entry, elemPrefix, {});
                    }
                    break;
                }

                default:
                    break;
            }
        }
    }

    // --- Pass 2: Lowering instances, assigns, processes, properties ---------

    void lowerInstance(const ast::InstanceSymbol& inst) {
        lowerScope(inst.body);
    }

    void lowerScope(const ast::Scope& scope) {
        for (const auto& member : scope.members()) {
            switch (member.kind) {
                case ast::SymbolKind::ContinuousAssign: {
                    const auto& ca = member.as<ast::ContinuousAssignSymbol>();
                    lowerContinuousAssign(ca.getAssignment());
                    break;
                }

                case ast::SymbolKind::ProceduralBlock: {
                    const auto& proc = member.as<ast::ProceduralBlockSymbol>();
                    lowerProceduralBlock(proc);
                    break;
                }

                case ast::SymbolKind::Instance: {
                    const auto& child = member.as<ast::InstanceSymbol>();
                    lowerChildPortConnections(child);
                    lowerInstance(child);
                    break;
                }

                case ast::SymbolKind::GenerateBlock: {
                    const auto& gen = member.as<ast::GenerateBlockSymbol>();
                    if (!gen.isUninstantiated)
                        lowerScope(gen);
                    break;
                }

                case ast::SymbolKind::GenerateBlockArray: {
                    const auto& arr = member.as<ast::GenerateBlockArraySymbol>();
                    for (const auto* entry : arr.entries) {
                        if (entry && !entry->isUninstantiated)
                            lowerScope(*entry);
                    }
                    break;
                }

                default:
                    break;
            }
        }
    }

    void bindWireDriver(ir::SignalId id, const ir::ExprPtr& rhs) {
        auto& sig = ts_.signals[id];
        sig.kind = ir::SignalKind::Wire;
        sig.def = coerceSort(rhs, sig.sort);
    }

    void bindWireSliceDriver(ir::SignalId id, uint32_t hi, uint32_t lo, const ir::ExprPtr& rhs) {
        auto& sig = ts_.signals[id];
        sig.kind = ir::SignalKind::Wire;
        ir::ExprPtr base = sig.def ? sig.def : defaultZero(sig.sort);
        sig.def = replaceSlice(base, sig.sort.width, hi, lo, rhs);
    }

    void lowerChildPortConnections(const ast::InstanceSymbol& child) {
        Env emptyEnv;
        for (const auto* conn : child.getPortConnections()) {
            if (!conn || conn->port.kind != ast::SymbolKind::Port)
                continue;
            const auto& port = conn->port.as<ast::PortSymbol>();
            if (!port.internalSymbol)
                continue;
            auto itChild = symToSig_.find(port.internalSymbol);
            if (itChild == symToSig_.end())
                continue;
            const ir::SignalId childSigId = itChild->second;
            const ast::Expression* connExpr = conn->getExpression();
            if (!connExpr)
                continue;

            if (port.direction == ast::ArgumentDirection::In) {
                ir::ExprPtr val = lowerExpr(*connExpr, emptyEnv);
                bindWireDriver(childSigId, val);
            } else if (port.direction == ast::ArgumentDirection::Out) {
                // slang encodes output port bindings as AssignmentExpression(lhs = EmptyArg).
                if (const auto* assign = connExpr->as_if<ast::AssignmentExpression>()) {
                    ir::ExprPtr src = ts_.ref(childSigId);
                    assignContinuousLhs(assign->left(), src);
                } else {
                    assignContinuousLhs(*connExpr, ts_.ref(childSigId));
                }
            }
        }
    }

    void assignContinuousLhs(const ast::Expression& lhs, const ir::ExprPtr& rhs) {
        switch (lhs.kind) {
            case ast::ExpressionKind::NamedValue:
            case ast::ExpressionKind::HierarchicalValue: {
                const auto& nv = lhs.as<ast::ValueExpressionBase>();
                auto it = symToSig_.find(&nv.symbol);
                if (it == symToSig_.end())
                    throw LowerError("unknown LHS signal: " + std::string(nv.symbol.name));
                bindWireDriver(it->second, rhs);
                return;
            }
            case ast::ExpressionKind::ElementSelect: {
                const auto& sel = lhs.as<ast::ElementSelectExpression>();
                const auto* nv = sel.value().as_if<ast::ValueExpressionBase>();
                if (!nv)
                    throw LowerError("unsupported complex element-select LHS");
                auto it = symToSig_.find(&nv->symbol);
                if (it == symToSig_.end())
                    throw LowerError("unknown LHS signal in element select");
                auto idx = evalConstInt(sel.selector());
                if (!idx)
                    throw LowerError("non-constant element-select index on LHS");
                auto bit = static_cast<uint32_t>(
                    sel.value().type->getFixedRange().translateIndex(static_cast<int32_t>(*idx)));
                bindWireSliceDriver(it->second, bit, bit, rhs);
                return;
            }
            case ast::ExpressionKind::RangeSelect: {
                const auto& sel = lhs.as<ast::RangeSelectExpression>();
                const auto* nv = sel.value().as_if<ast::ValueExpressionBase>();
                if (!nv)
                    throw LowerError("unsupported complex range-select LHS");
                auto it = symToSig_.find(&nv->symbol);
                if (it == symToSig_.end())
                    throw LowerError("unknown LHS signal in range select");
                auto [hi, lo] = evalRangeBounds(sel);
                bindWireSliceDriver(it->second, hi, lo, rhs);
                return;
            }
            default:
                throw LowerError("unsupported continuous assignment LHS kind");
        }
    }

    void lowerContinuousAssign(const ast::Expression& expr) {
        const auto* assign = expr.as_if<ast::AssignmentExpression>();
        if (!assign)
            throw LowerError("expected assignment expression in continuous assign");
        Env emptyEnv;
        ir::ExprPtr rhs = lowerExpr(assign->right(), emptyEnv);
        assignContinuousLhs(assign->left(), rhs);
    }

    // --- Procedural blocks (always_comb, always_ff, initial, assertions) ----

    struct ResetInfo {
        const ast::Symbol* sym = nullptr;
        bool activeLow = false;
    };

    std::optional<ResetInfo> detectAsyncReset(const ast::TimingControl& timing) {
        std::vector<const ast::SignalEventControl*> events;
        if (timing.kind == ast::TimingControlKind::SignalEvent) {
            events.push_back(&timing.as<ast::SignalEventControl>());
        } else if (timing.kind == ast::TimingControlKind::EventList) {
            for (const auto* ev : timing.as<ast::EventListControl>().events) {
                if (ev && ev->kind == ast::TimingControlKind::SignalEvent)
                    events.push_back(&ev->as<ast::SignalEventControl>());
            }
        }
        if (events.size() < 2)
            return std::nullopt;
        // Convention: first event is clock, second is async reset.
        const auto* rstEv = events[1];
        if (const auto* nv = rstEv->expr.as_if<ast::ValueExpressionBase>()) {
            ResetInfo info;
            info.sym = &nv->symbol;
            info.activeLow = (rstEv->edge == ast::EdgeKind::NegEdge);
            return info;
        }
        return std::nullopt;
    }

    /// Checks whether `condExpr` tests `rstInfo` being active (e.g. `!rst_n` or `rst`).
    bool matchesResetCond(const ast::Expression& condExpr, const std::optional<ResetInfo>& rstInfo) {
        const ast::Expression* inner = &condExpr;
        bool negated = false;
        while (inner->kind == ast::ExpressionKind::UnaryOp) {
            const auto& u = inner->as<ast::UnaryExpression>();
            if (u.op == ast::UnaryOperator::LogicalNot || u.op == ast::UnaryOperator::BitwiseNot) {
                negated = !negated;
                inner = &u.operand();
            } else {
                break;
            }
        }
        if (inner->kind == ast::ExpressionKind::Conversion)
            inner = &inner->as<ast::ConversionExpression>().operand();

        const auto* nv = inner->as_if<ast::ValueExpressionBase>();
        if (!nv)
            return false;

        if (rstInfo)
            return (&nv->symbol == rstInfo->sym) && (negated == rstInfo->activeLow);

        // Fallback for synchronous reset without async edge: match *rst* / *reset* name.
        std::string name(nv->symbol.name);
        std::transform(name.begin(), name.end(), name.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return name.find("rst") != std::string::npos || name.find("reset") != std::string::npos;
    }

    const ast::Statement* findResetBranch(const ast::Statement& stmt,
                                          const std::optional<ResetInfo>& rstInfo) {
        const ast::Statement* cur = &stmt;
        while (cur) {
            if (cur->kind == ast::StatementKind::Block) {
                cur = &cur->as<ast::BlockStatement>().body;
            } else if (cur->kind == ast::StatementKind::List) {
                const auto& list = cur->as<ast::StatementList>().list;
                if (list.size() == 1)
                    cur = list[0];
                else
                    break;
            } else {
                break;
            }
        }
        if (!cur || cur->kind != ast::StatementKind::Conditional)
            return nullptr;
        const auto& cond = cur->as<ast::ConditionalStatement>();
        if (cond.conditions.size() == 1 && matchesResetCond(*cond.conditions[0].expr, rstInfo))
            return &cond.ifTrue;
        return nullptr;
    }

    void lowerProceduralBlock(const ast::ProceduralBlockSymbol& proc) {
        const ast::Statement& body = proc.getBody();

        if (proc.isFromAssertion) {
            Env env;
            execStatement(body, env, env, ir::mkTrue(), /*isSequential=*/false, "");
            return;
        }

        if (proc.procedureKind == ast::ProceduralBlockKind::AlwaysComb ||
            proc.procedureKind == ast::ProceduralBlockKind::AlwaysLatch) {
            Env blockingEnv;
            Env dummyNba;
            execStatement(body, blockingEnv, dummyNba, ir::mkTrue(), /*isSequential=*/false, "");
            for (const auto& [sym, val] : blockingEnv) {
                if (auto it = symToSig_.find(sym); it != symToSig_.end())
                    bindWireDriver(it->second, val);
            }
            return;
        }

        if (proc.procedureKind == ast::ProceduralBlockKind::AlwaysFF ||
            proc.procedureKind == ast::ProceduralBlockKind::Always) {
            const ast::Statement* inner = &body;
            std::optional<ResetInfo> rstInfo;
            bool isClocked = (proc.procedureKind == ast::ProceduralBlockKind::AlwaysFF);

            if (body.kind == ast::StatementKind::Timed) {
                const auto& timed = body.as<ast::TimedStatement>();
                inner = &timed.stmt;
                if (timed.timing.kind == ast::TimingControlKind::ImplicitEvent) {
                    // `always @*` is combinational!
                    Env blockingEnv;
                    Env dummyNba;
                    execStatement(*inner, blockingEnv, dummyNba, ir::mkTrue(), false, "");
                    for (const auto& [sym, val] : blockingEnv) {
                        if (auto it = symToSig_.find(sym); it != symToSig_.end())
                            bindWireDriver(it->second, val);
                    }
                    return;
                }
                isClocked = true;
                rstInfo = detectAsyncReset(timed.timing);
            }

            if (!isClocked)
                throw LowerError("unsupported unclocked `always` block");

            // Extract `init` values from the reset branch (if present).
            if (const auto* rstBranch = findResetBranch(*inner, rstInfo)) {
                Env rstBlock;
                Env rstNba;
                execStatement(*rstBranch, rstBlock, rstNba, ir::mkTrue(), /*isSequential=*/true, "");
                for (const auto& [sym, val] : rstNba) {
                    if (auto it = symToSig_.find(sym); it != symToSig_.end()) {
                        auto& sig = ts_.signals[it->second];
                        sig.kind = ir::SignalKind::State;
                        sig.init = coerceSort(val, sig.sort);
                    }
                }
            }

            // Symbolically execute the full sequential body for next-state functions.
            Env blockingEnv;
            Env nbaEnv;
            execStatement(*inner, blockingEnv, nbaEnv, ir::mkTrue(), /*isSequential=*/true, "");

            for (const auto& [sym, val] : nbaEnv) {
                if (auto it = symToSig_.find(sym); it != symToSig_.end()) {
                    auto& sig = ts_.signals[it->second];
                    sig.kind = ir::SignalKind::State;
                    sig.next = coerceSort(val, sig.sort);
                }
            }
            return;
        }

        if (proc.procedureKind == ast::ProceduralBlockKind::Initial) {
            Env blockingEnv;
            Env nbaEnv;
            execStatement(body, blockingEnv, nbaEnv, ir::mkTrue(), /*isSequential=*/false, "");
            for (const auto& [sym, val] : blockingEnv) {
                if (auto it = symToSig_.find(sym); it != symToSig_.end()) {
                    auto& sig = ts_.signals[it->second];
                    sig.kind = ir::SignalKind::State;
                    sig.init = coerceSort(val, sig.sort);
                }
            }
            return;
        }

        throw LowerError("unsupported procedural block kind");
    }

    // --- Statement symbolic execution ---------------------------------------

    ir::ExprPtr readSymbol(const ast::Symbol& sym, const Env& blockingEnv) {
        if (auto it = blockingEnv.find(&sym); it != blockingEnv.end())
            return it->second;
        if (auto it = symToSig_.find(&sym); it != symToSig_.end())
            return ts_.ref(it->second);
        throw LowerError("reference to unknown symbol: " + std::string(sym.name));
    }

    void writeTarget(const ast::Expression& lhs, const ir::ExprPtr& rhs, Env& blockingEnv,
                     Env& targetEnv) {
        switch (lhs.kind) {
            case ast::ExpressionKind::NamedValue:
            case ast::ExpressionKind::HierarchicalValue: {
                const auto& nv = lhs.as<ast::ValueExpressionBase>();
                auto sort = typeToSort(nv.symbol.getType());
                if (!sort)
                    throw LowerError("unsupported LHS variable type: " +
                                     std::string(nv.symbol.name));
                targetEnv[&nv.symbol] = coerceSort(rhs, *sort);
                return;
            }
            case ast::ExpressionKind::ElementSelect: {
                const auto& sel = lhs.as<ast::ElementSelectExpression>();
                const auto* nv = sel.value().as_if<ast::ValueExpressionBase>();
                if (!nv)
                    throw LowerError("unsupported element-select LHS in procedural block");
                auto idx = evalConstInt(sel.selector());
                if (!idx)
                    throw LowerError("non-constant element-select index on procedural LHS");
                auto bit = static_cast<uint32_t>(
                    sel.value().type->getFixedRange().translateIndex(static_cast<int32_t>(*idx)));
                ir::ExprPtr cur =
                    targetEnv.contains(&nv->symbol) ? targetEnv[&nv->symbol]
                                                    : readSymbol(nv->symbol, blockingEnv);
                targetEnv[&nv->symbol] = replaceSlice(cur, cur->sort.width, bit, bit, rhs);
                return;
            }
            case ast::ExpressionKind::RangeSelect: {
                const auto& sel = lhs.as<ast::RangeSelectExpression>();
                const auto* nv = sel.value().as_if<ast::ValueExpressionBase>();
                if (!nv)
                    throw LowerError("unsupported range-select LHS in procedural block");
                auto [hi, lo] = evalRangeBounds(sel);
                ir::ExprPtr cur =
                    targetEnv.contains(&nv->symbol) ? targetEnv[&nv->symbol]
                                                    : readSymbol(nv->symbol, blockingEnv);
                targetEnv[&nv->symbol] = replaceSlice(cur, cur->sort.width, hi, lo, rhs);
                return;
            }
            default:
                throw LowerError("unsupported procedural assignment LHS kind");
        }
    }

    void mergeEnvs(const ir::ExprPtr& cond, const Env& thenEnv, const Env& elseEnv, Env& outEnv,
                   const Env& fallbackReadEnv) {
        std::vector<const ast::Symbol*> keys;
        for (const auto& [k, _] : thenEnv)
            keys.push_back(k);
        for (const auto& [k, _] : elseEnv) {
            if (!thenEnv.contains(k))
                keys.push_back(k);
        }

        for (const auto* sym : keys) {
            auto lookup = [&](const Env& e) -> ir::ExprPtr {
                if (auto it = e.find(sym); it != e.end())
                    return it->second;
                if (auto it = outEnv.find(sym); it != outEnv.end())
                    return it->second;
                if (auto it = fallbackReadEnv.find(sym); it != fallbackReadEnv.end())
                    return it->second;
                if (auto it = symToSig_.find(sym); it != symToSig_.end())
                    return ts_.ref(it->second);
                auto sort = typeToSort(sym->as<ast::ValueSymbol>().getType());
                return defaultZero(*sort);
            };

            ir::ExprPtr tVal = lookup(thenEnv);
            ir::ExprPtr fVal = lookup(elseEnv);
            ir::Sort targetSort = tVal->sort;
            outEnv[sym] = ir::mkIte(cond, tVal, coerceSort(fVal, targetSort));
        }
    }

    void execStatement(const ast::Statement& stmt, Env& blockingEnv, Env& nbaEnv,
                       const ir::ExprPtr& pathCond, bool isSequential,
                       const std::string& label) {
        switch (stmt.kind) {
            case ast::StatementKind::Empty:
                return;

            case ast::StatementKind::List: {
                for (const auto* child : stmt.as<ast::StatementList>().list) {
                    if (child)
                        execStatement(*child, blockingEnv, nbaEnv, pathCond, isSequential, "");
                }
                return;
            }

            case ast::StatementKind::Block: {
                const auto& blk = stmt.as<ast::BlockStatement>();
                std::string blkLabel = label;
                if (blk.blockSymbol && !blk.blockSymbol->name.empty())
                    blkLabel = std::string(blk.blockSymbol->name);
                execStatement(blk.body, blockingEnv, nbaEnv, pathCond, isSequential, blkLabel);
                return;
            }

            case ast::StatementKind::VariableDeclaration: {
                const auto& decl = stmt.as<ast::VariableDeclStatement>();
                auto sort = typeToSort(decl.symbol.getType());
                if (!sort)
                    throw LowerError("unsupported local variable type: " +
                                     std::string(decl.symbol.name));
                if (const auto* init = decl.symbol.getInitializer())
                    blockingEnv[&decl.symbol] = coerceSort(lowerExpr(*init, blockingEnv), *sort);
                else
                    blockingEnv[&decl.symbol] = defaultZero(*sort);
                return;
            }

            case ast::StatementKind::ExpressionStatement: {
                const auto& es = stmt.as<ast::ExpressionStatement>();
                if (es.expr.kind != ast::ExpressionKind::Assignment)
                    throw LowerError("unsupported non-assignment expression statement");
                const auto& assign = es.expr.as<ast::AssignmentExpression>();
                ir::ExprPtr rhs = lowerExpr(assign.right(), blockingEnv);
                if (assign.isCompound()) {
                    ir::ExprPtr lhsVal = lowerExpr(assign.left(), blockingEnv);
                    rhs = lowerBinaryOp(*assign.op, lhsVal, rhs,
                                        *typeToSort(*assign.left().type));
                }
                Env& target = (assign.isNonBlocking() && isSequential) ? nbaEnv : blockingEnv;
                writeTarget(assign.left(), rhs, blockingEnv, target);
                return;
            }

            case ast::StatementKind::Conditional: {
                const auto& cs = stmt.as<ast::ConditionalStatement>();
                ir::ExprPtr cond = ir::mkTrue();
                for (const auto& c : cs.conditions) {
                    if (c.pattern)
                        throw LowerError("pattern matching in if-conditions is not supported");
                    cond = ir::mkAnd(cond, toBool(lowerExpr(*c.expr, blockingEnv)));
                }

                Env thenBlock = blockingEnv;
                Env thenNba = nbaEnv;
                execStatement(cs.ifTrue, thenBlock, thenNba, ir::mkAnd(pathCond, cond),
                              isSequential, "");

                Env elseBlock = blockingEnv;
                Env elseNba = nbaEnv;
                if (cs.ifFalse) {
                    execStatement(*cs.ifFalse, elseBlock, elseNba,
                                  ir::mkAnd(pathCond, ir::mkNot(cond)), isSequential, "");
                }

                mergeEnvs(cond, thenBlock, elseBlock, blockingEnv, blockingEnv);
                if (isSequential)
                    mergeEnvs(cond, thenNba, elseNba, nbaEnv, blockingEnv);
                return;
            }

            case ast::StatementKind::Case: {
                const auto& cs = stmt.as<ast::CaseStatement>();
                ir::ExprPtr sel = lowerExpr(cs.expr, blockingEnv);

                // Lower case as nested priority if/else chain.
                struct CaseBranch {
                    ir::ExprPtr cond;
                    const ast::Statement* stmt;
                };
                std::vector<CaseBranch> branches;
                for (const auto& grp : cs.items) {
                    ir::ExprPtr match = ir::mkFalse();
                    for (const auto* itemExpr : grp.expressions) {
                        ir::ExprPtr iv = coerceSort(lowerExpr(*itemExpr, blockingEnv), sel->sort);
                        match = ir::mkOr(match, ir::mkExpr(ir::Op::Eq, ir::Sort::boolean(),
                                                           {sel, iv}));
                    }
                    branches.push_back({match, grp.stmt});
                }

                execCaseBranches(branches, 0, cs.defaultCase, blockingEnv, nbaEnv, pathCond,
                                 isSequential);
                return;
            }

            case ast::StatementKind::ImmediateAssertion: {
                const auto& ia = stmt.as<ast::ImmediateAssertionStatement>();
                if (ia.assertionKind != ast::AssertionKind::Assert &&
                    ia.assertionKind != ast::AssertionKind::Assume) {
                    return; // ignore cover/expect in Phase 1
                }
                ir::Property prop;
                prop.kind = (ia.assertionKind == ast::AssertionKind::Assert)
                                ? ir::Property::Kind::Assert
                                : ir::Property::Kind::Assume;
                prop.name = label.empty()
                                ? ((prop.kind == ir::Property::Kind::Assert ? "assert_" : "assume_") +
                                   std::to_string(propCounter_++))
                                : label;
                prop.cond = toBool(lowerExpr(ia.cond, blockingEnv));
                prop.enable = pathCond;
                prop.location = locString(ia.sourceRange.start());
                prop.concurrent = false;
                ts_.properties.push_back(std::move(prop));
                return;
            }

            case ast::StatementKind::ConcurrentAssertion: {
                const auto& ca = stmt.as<ast::ConcurrentAssertionStatement>();
                lowerConcurrentAssertion(ca, label);
                return;
            }

            case ast::StatementKind::Timed: {
                execStatement(stmt.as<ast::TimedStatement>().stmt, blockingEnv, nbaEnv, pathCond,
                              isSequential, label);
                return;
            }

            default:
                throw LowerError("unsupported statement kind in FormalRNM subset");
        }
    }

    struct CaseBranch {
        ir::ExprPtr cond;
        const ast::Statement* stmt;
    };

    template <typename BranchVec>
    void execCaseBranches(const BranchVec& branches, size_t idx, const ast::Statement* defStmt,
                          Env& blockingEnv, Env& nbaEnv, const ir::ExprPtr& pathCond,
                          bool isSequential) {
        if (idx >= branches.size()) {
            if (defStmt)
                execStatement(*defStmt, blockingEnv, nbaEnv, pathCond, isSequential, "");
            return;
        }
        const auto& br = branches[idx];
        Env thenBlock = blockingEnv;
        Env thenNba = nbaEnv;
        execStatement(*br.stmt, thenBlock, thenNba, ir::mkAnd(pathCond, br.cond), isSequential, "");

        Env elseBlock = blockingEnv;
        Env elseNba = nbaEnv;
        execCaseBranches(branches, idx + 1, defStmt, elseBlock, elseNba,
                         ir::mkAnd(pathCond, ir::mkNot(br.cond)), isSequential);

        mergeEnvs(br.cond, thenBlock, elseBlock, blockingEnv, blockingEnv);
        if (isSequential)
            mergeEnvs(br.cond, thenNba, elseNba, nbaEnv, blockingEnv);
    }

    // --- Concurrent Assertions (SVA subset) ---------------------------------

    ir::SignalId synthesizeMonitor(const std::string& prefix, const ir::Sort& sort,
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

    ir::ExprPtr getOrCreateHasPast(const ir::ExprPtr& disableCond) {
        // Synthesize a per-property valid-previous-cycle monitor:
        //   init = 0, next = !disableCond
        auto id = synthesizeMonitor("has_past", ir::Sort::boolean(), ir::mkFalse(),
                                    ir::mkNot(disableCond));
        return ts_.ref(id);
    }

    void lowerConcurrentAssertion(const ast::ConcurrentAssertionStatement& ca,
                                  const std::string& label) {
        if (ca.assertionKind != ast::AssertionKind::Assert &&
            ca.assertionKind != ast::AssertionKind::Assume) {
            return;
        }

        const ast::AssertionExpr* spec = &ca.propertySpec;
        ir::ExprPtr disableCond = ir::mkFalse();
        Env emptyEnv;

        // Unwrap Clocking / DisableIff / StrongWeak wrappers.
        while (spec) {
            if (spec->kind == ast::AssertionExprKind::Clocking) {
                spec = &spec->as<ast::ClockingAssertionExpr>().expr;
            } else if (spec->kind == ast::AssertionExprKind::DisableIff) {
                const auto& dis = spec->as<ast::DisableIffAssertionExpr>();
                disableCond = ir::mkOr(disableCond, toBool(lowerExpr(dis.condition, emptyEnv)));
                spec = &dis.expr;
            } else if (spec->kind == ast::AssertionExprKind::StrongWeak) {
                spec = &spec->as<ast::StrongWeakAssertionExpr>().expr;
            } else {
                break;
            }
        }

        ir::Property prop;
        prop.kind = (ca.assertionKind == ast::AssertionKind::Assert) ? ir::Property::Kind::Assert
                                                                     : ir::Property::Kind::Assume;
        prop.name = label.empty()
                        ? ((prop.kind == ir::Property::Kind::Assert ? "prop_assert_" : "prop_assume_") +
                           std::to_string(propCounter_++))
                        : label;
        prop.location = locString(ca.sourceRange.start());
        prop.concurrent = true;

        ir::ExprPtr notDisabled = ir::mkNot(disableCond);

        // Handle non-overlapped implication (`ant |=> cons`) by synthesizing a 1-cycle monitor.
        if (spec->kind == ast::AssertionExprKind::Binary &&
            spec->as<ast::BinaryAssertionExpr>().op ==
                ast::BinaryAssertionOperator::NonOverlappedImplication) {
            const auto& bin = spec->as<ast::BinaryAssertionExpr>();

            bool antUsedPast = false;
            ir::ExprPtr ant = lowerAssertionBool(bin.left, antUsedPast);
            ir::ExprPtr antGuard = notDisabled;
            if (antUsedPast)
                antGuard = ir::mkAnd(antGuard, getOrCreateHasPast(disableCond));

            auto monId = synthesizeMonitor("imp", ir::Sort::boolean(), ir::mkFalse(),
                                           ir::mkAnd(antGuard, ant));

            bool consUsedPast = false;
            ir::ExprPtr cons = lowerAssertionBool(bin.right, consUsedPast);

            prop.enable = ir::mkAnd(notDisabled, ts_.ref(monId));
            prop.cond = cons;
            ts_.properties.push_back(std::move(prop));
            return;
        }

        bool usedPast = false;
        ir::ExprPtr cond = lowerAssertionBool(*spec, usedPast);
        prop.enable = usedPast ? ir::mkAnd(notDisabled, getOrCreateHasPast(disableCond))
                               : notDisabled;
        prop.cond = cond;
        ts_.properties.push_back(std::move(prop));
    }

    ir::ExprPtr lowerAssertionBool(const ast::AssertionExpr& ae, bool& usedPast) {
        Env emptyEnv;
        switch (ae.kind) {
            case ast::AssertionExprKind::Simple: {
                const auto& simp = ae.as<ast::SimpleAssertionExpr>();
                if (simp.repetition)
                    throw LowerError("SVA sequence repetitions are not supported in Phase 1");
                bool prevPast = activeUsedPast_;
                activeUsedPast_ = false;
                ir::ExprPtr res = toBool(lowerExpr(simp.expr, emptyEnv));
                if (activeUsedPast_)
                    usedPast = true;
                activeUsedPast_ = prevPast;
                return res;
            }
            case ast::AssertionExprKind::Clocking:
                return lowerAssertionBool(ae.as<ast::ClockingAssertionExpr>().expr, usedPast);
            case ast::AssertionExprKind::StrongWeak:
                return lowerAssertionBool(ae.as<ast::StrongWeakAssertionExpr>().expr, usedPast);
            case ast::AssertionExprKind::Unary: {
                const auto& u = ae.as<ast::UnaryAssertionExpr>();
                if (u.op == ast::UnaryAssertionOperator::Not)
                    return ir::mkNot(lowerAssertionBool(u.expr, usedPast));
                throw LowerError("unsupported unary SVA operator");
            }
            case ast::AssertionExprKind::Binary: {
                const auto& b = ae.as<ast::BinaryAssertionExpr>();
                ir::ExprPtr l = lowerAssertionBool(b.left, usedPast);
                ir::ExprPtr r = lowerAssertionBool(b.right, usedPast);
                switch (b.op) {
                    case ast::BinaryAssertionOperator::And: return ir::mkAnd(l, r);
                    case ast::BinaryAssertionOperator::Or: return ir::mkOr(l, r);
                    case ast::BinaryAssertionOperator::Implies:
                    case ast::BinaryAssertionOperator::OverlappedImplication:
                        return ir::mkImplies(l, r);
                    case ast::BinaryAssertionOperator::Iff:
                        return ir::mkExpr(ir::Op::Eq, ir::Sort::boolean(), {l, r});
                    default:
                        throw LowerError("unsupported binary SVA operator");
                }
            }
            default:
                throw LowerError("unsupported SVA assertion expression kind");
        }
    }

    // --- Expression lowering ------------------------------------------------

    std::pair<uint32_t, uint32_t> evalRangeBounds(const ast::RangeSelectExpression& sel) {
        auto range = sel.value().type->getFixedRange();
        auto lOpt = evalConstInt(sel.left());
        auto rOpt = evalConstInt(sel.right());
        if (!lOpt || !rOpt)
            throw LowerError("non-constant range-select bounds are not supported");

        int32_t lIdx = 0;
        int32_t rIdx = 0;
        switch (sel.getSelectionKind()) {
            case ast::RangeSelectionKind::Simple:
                lIdx = range.translateIndex(static_cast<int32_t>(*lOpt));
                rIdx = range.translateIndex(static_cast<int32_t>(*rOpt));
                break;
            case ast::RangeSelectionKind::IndexedUp: {
                int32_t base = range.translateIndex(static_cast<int32_t>(*lOpt));
                int32_t width = static_cast<int32_t>(*rOpt);
                rIdx = base;
                lIdx = base + width - 1;
                break;
            }
            case ast::RangeSelectionKind::IndexedDown: {
                int32_t base = range.translateIndex(static_cast<int32_t>(*lOpt));
                int32_t width = static_cast<int32_t>(*rOpt);
                lIdx = base;
                rIdx = base - width + 1;
                break;
            }
        }
        uint32_t hi = static_cast<uint32_t>(std::max(lIdx, rIdx));
        uint32_t lo = static_cast<uint32_t>(std::min(lIdx, rIdx));
        return {hi, lo};
    }

    ir::ExprPtr lowerBinaryOp(ast::BinaryOperator op, const ir::ExprPtr& rawL,
                              const ir::ExprPtr& rawR, const ir::Sort& resultSort) {
        using BO = ast::BinaryOperator;

        // Logical operators work on 1-bit booleans regardless of operand widths/sorts.
        if (op == BO::LogicalAnd)
            return ir::mkAnd(toBool(rawL), toBool(rawR));
        if (op == BO::LogicalOr)
            return ir::mkOr(toBool(rawL), toBool(rawR));
        if (op == BO::LogicalImplication)
            return ir::mkImplies(toBool(rawL), toBool(rawR));
        if (op == BO::LogicalEquivalence)
            return ir::mkExpr(ir::Op::Eq, ir::Sort::boolean(), {toBool(rawL), toBool(rawR)});

        // Shifts: preserve LHS sort, coerce RHS to BV.
        if (op == BO::LogicalShiftLeft || op == BO::ArithmeticShiftLeft)
            return ir::mkExpr(ir::Op::Shl, rawL->sort, {rawL, rawR});
        if (op == BO::LogicalShiftRight)
            return ir::mkExpr(ir::Op::LShr, rawL->sort, {rawL, rawR});
        if (op == BO::ArithmeticShiftRight)
            return ir::mkExpr(ir::Op::AShr, rawL->sort, {rawL, rawR});

        // Align operand sorts for arithmetic / bitwise / comparisons.
        ir::Sort commonSort = rawL->sort;
        if (rawL->sort.isReal() || rawR->sort.isReal()) {
            commonSort = ir::Sort::real();
        } else {
            uint32_t w = std::max(rawL->sort.width, rawR->sort.width);
            bool isSigned = rawL->sort.isSigned && rawR->sort.isSigned;
            commonSort = ir::Sort::bv(w, isSigned);
        }
        ir::ExprPtr l = coerceSort(rawL, commonSort);
        ir::ExprPtr r = coerceSort(rawR, commonSort);

        switch (op) {
            case BO::Add: return ir::mkExpr(ir::Op::Add, commonSort, {l, r});
            case BO::Subtract: return ir::mkExpr(ir::Op::Sub, commonSort, {l, r});
            case BO::Multiply: return ir::mkExpr(ir::Op::Mul, commonSort, {l, r});
            case BO::Divide: return ir::mkExpr(ir::Op::Div, commonSort, {l, r});
            case BO::Mod: return ir::mkExpr(ir::Op::Mod, commonSort, {l, r});
            case BO::BinaryAnd: return ir::mkExpr(ir::Op::BitAnd, commonSort, {l, r});
            case BO::BinaryOr: return ir::mkExpr(ir::Op::BitOr, commonSort, {l, r});
            case BO::BinaryXor: return ir::mkExpr(ir::Op::BitXor, commonSort, {l, r});
            case BO::BinaryXnor:
                return ir::mkExpr(ir::Op::BitNot, commonSort,
                                  {ir::mkExpr(ir::Op::BitXor, commonSort, {l, r})});
            case BO::Equality:
            case BO::CaseEquality:
                return ir::mkExpr(ir::Op::Eq, ir::Sort::boolean(), {l, r});
            case BO::Inequality:
            case BO::CaseInequality:
                return ir::mkExpr(ir::Op::Ne, ir::Sort::boolean(), {l, r});
            case BO::LessThan: return ir::mkExpr(ir::Op::Lt, ir::Sort::boolean(), {l, r});
            case BO::LessThanEqual: return ir::mkExpr(ir::Op::Le, ir::Sort::boolean(), {l, r});
            case BO::GreaterThan: return ir::mkExpr(ir::Op::Gt, ir::Sort::boolean(), {l, r});
            case BO::GreaterThanEqual: return ir::mkExpr(ir::Op::Ge, ir::Sort::boolean(), {l, r});
            default:
                (void)resultSort;
                throw LowerError("unsupported binary operator");
        }
    }

    ir::ExprPtr lowerExpr(const ast::Expression& expr, const Env& env) {
        switch (expr.kind) {
            case ast::ExpressionKind::IntegerLiteral:
                return svIntToIr(expr.as<ast::IntegerLiteral>().getValue());

            case ast::ExpressionKind::UnbasedUnsizedIntegerLiteral:
                return svIntToIr(expr.as<ast::UnbasedUnsizedIntegerLiteral>().getValue());

            case ast::ExpressionKind::RealLiteral:
                return ir::mkReal(doubleToExactRealText(expr.as<ast::RealLiteral>().getValue()));

            case ast::ExpressionKind::NamedValue:
            case ast::ExpressionKind::HierarchicalValue: {
                const auto& nv = expr.as<ast::ValueExpressionBase>();
                if (nv.symbol.kind == ast::SymbolKind::Parameter)
                    return constantToIr(nv.symbol.as<ast::ParameterSymbol>().getValue());
                if (nv.symbol.kind == ast::SymbolKind::EnumValue)
                    return constantToIr(nv.symbol.as<ast::EnumValueSymbol>().getValue());
                if (nv.symbol.kind == ast::SymbolKind::Genvar) {
                    ast::EvalContext ctx(design_.top());
                    return constantToIr(expr.eval(ctx));
                }
                return readSymbol(nv.symbol, env);
            }

            case ast::ExpressionKind::Conversion: {
                const auto& conv = expr.as<ast::ConversionExpression>();
                auto targetSort = typeToSort(*conv.type);
                if (!targetSort)
                    throw LowerError("unsupported conversion target type");
                ir::ExprPtr op = lowerExpr(conv.operand(), env);
                return coerceSort(op, *targetSort);
            }

            case ast::ExpressionKind::UnaryOp: {
                const auto& u = expr.as<ast::UnaryExpression>();
                ir::ExprPtr a = lowerExpr(u.operand(), env);
                using UO = ast::UnaryOperator;
                switch (u.op) {
                    case UO::Plus: return a;
                    case UO::Minus: return ir::mkExpr(ir::Op::Neg, a->sort, {a});
                    case UO::BitwiseNot: return ir::mkExpr(ir::Op::BitNot, a->sort, {a});
                    case UO::LogicalNot: return ir::mkNot(toBool(a));
                    case UO::BitwiseAnd: return ir::mkExpr(ir::Op::RedAnd, ir::Sort::boolean(), {a});
                    case UO::BitwiseOr: return ir::mkExpr(ir::Op::RedOr, ir::Sort::boolean(), {a});
                    case UO::BitwiseXor: return ir::mkExpr(ir::Op::RedXor, ir::Sort::boolean(), {a});
                    case UO::BitwiseNand:
                        return ir::mkNot(ir::mkExpr(ir::Op::RedAnd, ir::Sort::boolean(), {a}));
                    case UO::BitwiseNor:
                        return ir::mkNot(ir::mkExpr(ir::Op::RedOr, ir::Sort::boolean(), {a}));
                    case UO::BitwiseXnor:
                        return ir::mkNot(ir::mkExpr(ir::Op::RedXor, ir::Sort::boolean(), {a}));
                    default:
                        throw LowerError("unsupported unary operator");
                }
            }

            case ast::ExpressionKind::BinaryOp: {
                const auto& b = expr.as<ast::BinaryExpression>();
                auto resSort = typeToSort(*b.type);
                if (!resSort)
                    throw LowerError("unsupported binary expression result type");
                ir::ExprPtr l = lowerExpr(b.left(), env);
                ir::ExprPtr r = lowerExpr(b.right(), env);
                return lowerBinaryOp(b.op, l, r, *resSort);
            }

            case ast::ExpressionKind::ConditionalOp: {
                const auto& c = expr.as<ast::ConditionalExpression>();
                auto resSort = typeToSort(*c.type);
                if (!resSort)
                    throw LowerError("unsupported conditional expression result type");
                ir::ExprPtr cond = ir::mkTrue();
                for (const auto& item : c.conditions)
                    cond = ir::mkAnd(cond, toBool(lowerExpr(*item.expr, env)));
                ir::ExprPtr tVal = coerceSort(lowerExpr(c.left(), env), *resSort);
                ir::ExprPtr fVal = coerceSort(lowerExpr(c.right(), env), *resSort);
                return ir::mkIte(cond, tVal, fVal);
            }

            case ast::ExpressionKind::Concatenation: {
                const auto& cat = expr.as<ast::ConcatenationExpression>();
                std::vector<ir::ExprPtr> parts;
                uint32_t totalW = 0;
                for (const auto* op : cat.operands()) {
                    ir::ExprPtr p = lowerExpr(*op, env);
                    if (!p->sort.isBV())
                        throw LowerError("non-bitvector operand in concatenation");
                    totalW += p->sort.width;
                    parts.push_back(std::move(p));
                }
                return ir::mkExpr(ir::Op::Concat, ir::Sort::bv(totalW, false), std::move(parts));
            }

            case ast::ExpressionKind::Replication: {
                const auto& rep = expr.as<ast::ReplicationExpression>();
                auto cnt = evalConstInt(rep.count());
                if (!cnt || *cnt <= 0)
                    throw LowerError("replication count must be a positive constant");
                ir::ExprPtr inner = lowerExpr(rep.concat(), env);
                if (!inner->sort.isBV())
                    throw LowerError("non-bitvector operand in replication");
                std::vector<ir::ExprPtr> parts(static_cast<size_t>(*cnt), inner);
                uint32_t totalW = inner->sort.width * static_cast<uint32_t>(*cnt);
                return ir::mkExpr(ir::Op::Concat, ir::Sort::bv(totalW, false), std::move(parts));
            }

            case ast::ExpressionKind::ElementSelect: {
                const auto& sel = expr.as<ast::ElementSelectExpression>();
                ir::ExprPtr val = lowerExpr(sel.value(), env);
                auto idx = evalConstInt(sel.selector());
                if (!idx)
                    throw LowerError("dynamic bit-select index is not supported yet");
                auto bit = static_cast<uint32_t>(
                    sel.value().type->getFixedRange().translateIndex(static_cast<int32_t>(*idx)));
                return ir::mkExtract(val, bit, bit);
            }

            case ast::ExpressionKind::RangeSelect: {
                const auto& sel = expr.as<ast::RangeSelectExpression>();
                ir::ExprPtr val = lowerExpr(sel.value(), env);
                auto [hi, lo] = evalRangeBounds(sel);
                return ir::mkExtract(val, hi, lo);
            }

            case ast::ExpressionKind::Call: {
                const auto& call = expr.as<ast::CallExpression>();
                if (!call.isSystemCall())
                    throw LowerError("user-defined function calls are not supported yet");
                return lowerSystemCall(call, env);
            }

            default:
                throw LowerError("unsupported expression kind in FormalRNM subset");
        }
    }

    ir::ExprPtr lowerSystemCall(const ast::CallExpression& call, const Env& env) {
        auto name = call.getSubroutineName();
        auto args = call.arguments();

        if (name == "$itor") {
            if (args.size() != 1)
                throw LowerError("$itor expects 1 argument");
            ir::ExprPtr a = lowerExpr(*args[0], env);
            if (a->sort.isReal())
                return a;
            return ir::mkExpr(ir::Op::IntToReal, ir::Sort::real(), {a});
        }

        if (name == "$rtoi") {
            if (args.size() != 1)
                throw LowerError("$rtoi expects 1 argument");
            ir::ExprPtr a = coerceSort(lowerExpr(*args[0], env), ir::Sort::real());
            return ir::mkExpr(ir::Op::RealToIntTrunc, ir::Sort::bv(32, true), {a});
        }

        if (name == "$signed") {
            if (args.size() != 1)
                throw LowerError("$signed expects 1 argument");
            ir::ExprPtr a = lowerExpr(*args[0], env);
            if (!a->sort.isBV())
                throw LowerError("$signed requires a bit-vector operand");
            return coerceSort(a, ir::Sort::bv(a->sort.width, true));
        }

        if (name == "$unsigned") {
            if (args.size() != 1)
                throw LowerError("$unsigned expects 1 argument");
            ir::ExprPtr a = lowerExpr(*args[0], env);
            if (!a->sort.isBV())
                throw LowerError("$unsigned requires a bit-vector operand");
            return coerceSort(a, ir::Sort::bv(a->sort.width, false));
        }

        if (name == "$past") {
            if (args.empty())
                throw LowerError("$past expects at least 1 argument");
            int64_t ticks = 1;
            if (args.size() >= 2 && args[1]->kind != ast::ExpressionKind::EmptyArgument) {
                auto t = evalConstInt(*args[1]);
                if (!t || *t <= 0)
                    throw LowerError("$past number of ticks must be a positive constant");
                ticks = *t;
            }
            ir::ExprPtr cur = lowerExpr(*args[0], env);
            for (int64_t i = 0; i < ticks; ++i) {
                auto monId = synthesizeMonitor("past", cur->sort, /*init=*/nullptr, cur);
                cur = ts_.ref(monId);
            }
            activeUsedPast_ = true;
            return cur;
        }

        throw LowerError("unsupported system function: " + std::string(name));
    }

    Design& design_;
    const slang::SourceManager& sm_;
    ir::TransitionSystem ts_;
    std::unordered_map<const ast::Symbol*, ir::SignalId> symToSig_;
    uint32_t propCounter_ = 0;
    uint32_t monCounter_ = 0;
    bool activeUsedPast_ = false;
};

} // namespace

ir::TransitionSystem lower(Design& design) {
    AstLowerer lowerer(design);
    return lowerer.run();
}

} // namespace formalrnm
