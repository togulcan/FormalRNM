// SPDX-License-Identifier: MIT
#include "expr_emitter.hpp"

#include "bit_ops.hpp"
#include "rational.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace formalrnm::smt {

namespace {

using ir::Op;

bool isLeaf(Op op) {
    return op == Op::ConstBV || op == Op::ConstReal || op == Op::Var;
}

/// Operators with a direct translation to an SMT `Bool` term.
bool isNativeBoolOp(Op op) {
    switch (op) {
        case Op::LogNot:
        case Op::LogAnd:
        case Op::LogOr:
        case Op::RedAnd:
        case Op::RedOr:
        case Op::Eq:
        case Op::Ne:
        case Op::Lt:
        case Op::Le:
        case Op::Gt:
        case Op::Ge: return true;
        default: return false;
    }
}

/// True if a divisor is a constant other than zero.
bool isNonZeroConst(const ir::ExprPtr& e) {
    if (e->op == Op::ConstBV)
        return !ir::bvIsZero(e->bits());
    if (e->op != Op::ConstReal)
        return false;
    if (auto r = ir::parseSmallReal(e->text()))
        return r->num != 0;
    // Too long for exact 64-bit arithmetic: any digit other than zero in the numerator will do.
    const std::string& text = e->text();
    return text.substr(0, text.find_first_of("eE/")).find_first_of("123456789") !=
           std::string::npos;
}

std::string call(const char* op, const std::string& a, const std::string& b) {
    return "(" + std::string(op) + " " + a + " " + b + ")";
}

std::string extract(const std::string& a, uint32_t hi, uint32_t lo) {
    return "((_ extract " + std::to_string(hi) + " " + std::to_string(lo) + ") " + a + ")";
}

std::string resizeBV(const std::string& a, uint32_t srcW, uint32_t targetW, bool isSigned) {
    if (srcW == targetW)
        return a;
    if (targetW < srcW)
        return extract(a, targetW - 1, 0);
    return std::string("((_ ") + (isSigned ? "sign_extend " : "zero_extend ") +
           std::to_string(targetW - srcW) + ") " + a + ")";
}

std::string valueToBool(const std::string& term, const ir::Sort& sort) {
    if (sort.isReal())
        return "(not (= " + term + " 0.0))";
    if (sort.width == 1)
        return "(= " + term + " #b1)";
    return "(not (= " + term + " " + formatBvZero(sort.width) + "))";
}

std::string bv1FromBool(const std::string& b) {
    if (b == "true")
        return "#b1";
    if (b == "false")
        return "#b0";
    return "(ite " + b + " #b1 #b0)";
}

void requireExpr(const ir::ExprPtr& e) {
    if (!e)
        throw std::runtime_error("null IR expression encountered during SMT export");
}

} // namespace

size_t ExprEmitter::BridgeKeyHash::operator()(const BridgeKey& k) const noexcept {
    size_t h = std::hash<uint8_t>{}(static_cast<uint8_t>(k.op));
    return h ^ (std::hash<std::string>{}(k.argTerm) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2));
}

ExprEmitter::ExprEmitter(const ir::TransitionSystem& ts, SymbolAllocator& syms,
                         VarLookupFn varLookup, Sharing sharing, std::string suffix) :
    ts_(ts),
    syms_(syms),
    varLookup_(std::move(varLookup)),
    sharing_(sharing),
    suffix_(std::move(suffix)) {}

void ExprEmitter::registerRoot(const ir::ExprPtr& root) {
    if (!root || ++refCounts_[root.get()] > 1)
        return; // the children have been counted already
    for (const auto& a : root->args)
        registerRoot(a);
}

void ExprEmitter::registerProperty(const ir::Property& prop, bool withAntecedent) {
    registerRoot(prop.enable);
    if (withAntecedent)
        registerRoot(prop.antecedent);
    registerRoot(prop.cond);
}

void ExprEmitter::addNamedDef(std::string name, std::string sort, std::string body) {
    defs_.push_back({std::move(name), std::move(sort), std::move(body)});
}

// --- Sharing ----------------------------------------------------------------

bool ExprEmitter::isShared(const ir::ExprPtr& e) const {
    const auto it = refCounts_.find(e.get());
    return !isLeaf(e->op) && it != refCounts_.end() && it->second > 1;
}

const std::string& ExprEmitter::reuse(const Emitted& emitted) {
    curMaxLetLevel_ = std::max(curMaxLetLevel_, emitted.letLevel);
    return emitted.text;
}

template <typename EmitRaw>
ExprEmitter::Emitted ExprEmitter::emitShared(const ir::ExprPtr& e, const char* namePrefix,
                                             const std::string& sort, EmitRaw&& emitRaw) {
    const uint32_t outerLevel = curMaxLetLevel_;
    curMaxLetLevel_ = 0;
    std::string result = emitRaw();
    if (isShared(e)) {
        std::string alias =
            syms_.alloc(namePrefix + std::to_string(helperCounter_++) + suffix_);
        if (sharing_ == Sharing::Let) {
            const uint32_t level = ++curMaxLetLevel_;
            lets_.push_back({alias, std::move(result), level});
        } else {
            defs_.push_back({alias, sort, std::move(result)});
        }
        result = std::move(alias);
    }
    const uint32_t level = curMaxLetLevel_;
    curMaxLetLevel_ = std::max(outerLevel, level);
    return {std::move(result), level};
}

std::string ExprEmitter::wrapWithLets(std::string body) const {
    if (lets_.empty())
        return body;
    uint32_t maxLevel = 0;
    for (const auto& b : lets_)
        maxLevel = std::max(maxLevel, b.level);

    std::vector<std::vector<const LetBinding*>> groups(maxLevel + 1);
    for (const auto& b : lets_)
        groups[b.level].push_back(&b);

    std::string cur = std::move(body);
    for (uint32_t lvl = maxLevel; lvl >= 1; --lvl) {
        if (groups[lvl].empty())
            continue;
        std::string wrapped = "(let (";
        for (size_t i = 0; i < groups[lvl].size(); ++i) {
            if (i > 0)
                wrapped.push_back(' ');
            wrapped += "(" + groups[lvl][i]->name + " " + groups[lvl][i]->expr + ")";
        }
        wrapped += ") " + cur + ")";
        cur = std::move(wrapped);
    }
    return cur;
}

// --- Entry points -------------------------------------------------------------

std::string ExprEmitter::emit(const ir::ExprPtr& e) {
    requireExpr(e);
    if (auto it = memo_.find(e.get()); it != memo_.end())
        return reuse(it->second);
    Emitted result = emitShared(e, "_e", formatSort(e->sort), [&] { return emitUncached(e); });
    return memo_.emplace(e.get(), std::move(result)).first->second.text;
}

std::string ExprEmitter::emitBool(const ir::ExprPtr& e) {
    requireExpr(e);
    if (auto it = boolMemo_.find(e.get()); it != boolMemo_.end())
        return reuse(it->second);
    if (auto it = memo_.find(e.get()); it != memo_.end())
        return valueToBool(reuse(it->second), e->sort);
    if (auto b = e->constBool())
        return *b ? "true" : "false";
    if (!isNativeBoolOp(e->op))
        return valueToBool(emit(e), e->sort);

    Emitted result = emitShared(e, "_b", "Bool", [&] { return emitNativeBool(e); });
    return boolMemo_.emplace(e.get(), std::move(result)).first->second.text;
}

std::string ExprEmitter::emitPropertyHolds(const ir::Property& prop) {
    std::string cond = emitBool(prop.cond);
    if (!prop.enable)
        return cond;
    std::string en = emitBool(prop.enable);
    if (en == "true")
        return cond;
    if (en == "false")
        return "true";
    return "(=> " + en + " " + cond + ")";
}

std::string ExprEmitter::emitPropertyViolation(const ir::Property& prop) {
    std::string notCond = "(not " + emitBool(prop.cond) + ")";
    if (!prop.enable)
        return notCond;
    std::string en = emitBool(prop.enable);
    return joinAnd({en, notCond});
}

std::string ExprEmitter::emitCoverHit(const ir::Property& prop) {
    std::vector<std::string> parts;
    if (prop.enable)
        parts.push_back(emitBool(prop.enable));
    if (prop.antecedent)
        parts.push_back(emitBool(prop.antecedent));
    parts.push_back(emitBool(prop.cond));
    return joinAnd(parts);
}

// --- Operators ------------------------------------------------------------------

std::string ExprEmitter::emitUncached(const ir::ExprPtr& e) {
    const bool real = e->sort.isReal();
    switch (e->op) {
        case Op::ConstBV: return formatBvLiteral(e->bits(), e->sort.width);
        case Op::ConstReal: return formatRealLiteral(e->text());
        case Op::Var: return emitVar(e);

        case Op::BitNot: return emitUnary("bvnot", e);
        case Op::Neg: return emitUnary(real ? "-" : "bvneg", e);
        case Op::RedXor: return emitRedXor(e);

        case Op::Add: return emitBinary(real ? "+" : "bvadd", e);
        case Op::Sub: return emitBinary(real ? "-" : "bvsub", e);
        case Op::Mul: return emitBinary(real ? "*" : "bvmul", e);
        case Op::Div:
        case Op::Mod: return emitDivision(e);
        case Op::BitAnd: return emitBinary("bvand", e);
        case Op::BitOr: return emitBinary("bvor", e);
        case Op::BitXor: return emitBinary("bvxor", e);
        case Op::Shl:
        case Op::LShr:
        case Op::AShr: return emitShift(e);

        case Op::LogNot:
        case Op::LogAnd:
        case Op::LogOr:
        case Op::RedAnd:
        case Op::RedOr:
        case Op::Eq:
        case Op::Ne:
        case Op::Lt:
        case Op::Le:
        case Op::Gt:
        case Op::Ge: return bv1FromBool(emitNativeBool(e));

        case Op::Ite: {
            std::string c = emitBool(e->args[0]);
            std::string t = emit(e->args[1]);
            std::string f = emit(e->args[2]);
            return "(ite " + c + " " + t + " " + f + ")";
        }
        case Op::Concat: return emitConcat(e);
        case Op::Extract: return extract(emit(e->args[0]), e->hi(), e->lo());
        case Op::ZExt:
        case Op::SExt:
            return resizeBV(emit(e->args[0]), e->args[0]->sort.width, e->sort.width,
                            /*isSigned=*/e->op == Op::SExt);

        case Op::IntToReal: return emitIntToReal(e);
        case Op::RealToIntTrunc:
        case Op::RealToIntRound: return emitRealToInt(e);
    }
    throw std::runtime_error("unsupported IR operator during SMT export");
}

std::string ExprEmitter::emitNativeBool(const ir::ExprPtr& e) {
    switch (e->op) {
        case Op::LogNot: return "(not " + emitBool(e->args[0]) + ")";
        case Op::LogAnd:
        case Op::LogOr: {
            std::string a = emitBool(e->args[0]);
            std::string b = emitBool(e->args[1]);
            return e->op == Op::LogAnd ? joinAnd({a, b}) : joinOr({a, b});
        }
        case Op::RedAnd:
            return equality(emit(e->args[0]), formatBvAllOnes(e->args[0]->sort.width));
        case Op::RedOr:
            return "(not " + equality(emit(e->args[0]), formatBvZero(e->args[0]->sort.width)) + ")";
        default: return emitCompare(e);
    }
}

std::string ExprEmitter::emitCompare(const ir::ExprPtr& e) {
    std::string a = emit(e->args[0]);
    std::string b = emit(e->args[1]);
    if (e->op == Op::Eq)
        return equality(a, b);
    if (e->op == Op::Ne)
        return "(not " + equality(a, b) + ")";

    struct Names {
        const char* real;
        const char* isSigned;
        const char* isUnsigned;
    };
    const Names names = e->op == Op::Lt   ? Names{"<", "bvslt", "bvult"}
                        : e->op == Op::Le ? Names{"<=", "bvsle", "bvule"}
                        : e->op == Op::Gt ? Names{">", "bvsgt", "bvugt"}
                                          : Names{">=", "bvsge", "bvuge"};
    const ir::Sort& sort = e->args[0]->sort;
    return call(sort.isReal()   ? names.real
                : sort.isSigned ? names.isSigned
                                : names.isUnsigned,
                a, b);
}

std::string ExprEmitter::emitVar(const ir::ExprPtr& e) {
    const ir::SignalId id = e->var();
    if (inlineWireLookup_) {
        if (ir::ExprPtr def = inlineWireLookup_(id))
            return emitInlineWire(id, def);
    }
    usedSignals_.insert(id);
    return varLookup_(id);
}

std::string ExprEmitter::emitInlineWire(ir::SignalId id, const ir::ExprPtr& def) {
    if (auto it = wireMemo_.find(id); it != wireMemo_.end())
        return reuse(it->second);
    const uint32_t outerLevel = curMaxLetLevel_;
    curMaxLetLevel_ = 0;
    std::string body = emit(def);
    const uint32_t level = curMaxLetLevel_ + 1;
    std::string alias = syms_.alloc("_w_" + ts_.signals[id].name + suffix_);
    lets_.push_back({alias, std::move(body), level});
    wireMemo_.emplace(id, Emitted{alias, level});
    curMaxLetLevel_ = std::max(outerLevel, level);
    return alias;
}

std::string ExprEmitter::emitUnary(const char* op, const ir::ExprPtr& e) {
    return "(" + std::string(op) + " " + emit(e->args[0]) + ")";
}

std::string ExprEmitter::emitBinary(const char* op, const ir::ExprPtr& e) {
    std::string a = emit(e->args[0]); // the order of the calls determines the generated names
    std::string b = emit(e->args[1]);
    return call(op, a, b);
}

/// Division and modulo. The result of dividing by zero is an arbitrary value.
std::string ExprEmitter::emitDivision(const ir::ExprPtr& e) {
    const bool isDiv = e->op == Op::Div;
    const bool real = e->sort.isReal();
    const char* op = real              ? "/"
                     : e->sort.isSigned ? (isDiv ? "bvsdiv" : "bvsrem")
                                        : (isDiv ? "bvudiv" : "bvurem");
    std::string a = emit(e->args[0]);
    std::string b = emit(e->args[1]);
    std::string result = call(op, a, b);
    if (isNonZeroConst(e->args[1]))
        return result;

    const uint32_t width = e->args[0]->sort.width;
    const std::string undef =
        declareAux((real ? "__rdiv0_" : isDiv ? "__div0_" : "__mod0_") + nextAuxSuffix(),
                   real ? "Real" : formatSort(ir::Sort::bv(width, false)));
    return "(ite " + equality(b, real ? "0.0" : formatBvZero(width)) + " " + undef + " " + result +
           ")";
}

/// IEEE 1800 §11.4.10: the count is unsigned and may be wider than the shifted value, whereas
/// SMT-LIB2 requires equal widths.
std::string ExprEmitter::emitShift(const ir::ExprPtr& e) {
    std::string a = emit(e->args[0]);
    std::string b = emit(e->args[1]);
    const uint32_t aw = e->args[0]->sort.width;
    const uint32_t bw = e->args[1]->sort.width;
    const bool signFill = e->op == Op::AShr && e->args[0]->sort.isSigned;
    const char* op = e->op == Op::Shl ? "bvshl" : signFill ? "bvashr" : "bvlshr";
    if (bw <= aw)
        return call(op, a, resizeBV(b, bw, aw, /*isSigned=*/false));

    // Any of the count's upper bits shifts everything out.
    std::string allOut = formatBvZero(aw);
    if (signFill)
        allOut = "(ite " + equality(extract(a, aw - 1, aw - 1), "#b1") + " " + formatBvAllOnes(aw) +
                 " " + allOut + ")";
    return "(ite (not " + equality(extract(b, bw - 1, aw), formatBvZero(bw - aw)) + ") " + allOut +
           " " + call(op, a, extract(b, aw - 1, 0)) + ")";
}

std::string ExprEmitter::emitRedXor(const ir::ExprPtr& e) {
    std::string a = emit(e->args[0]);
    std::string acc = extract(a, 0, 0);
    for (uint32_t i = 1; i < e->args[0]->sort.width; ++i)
        acc = call("bvxor", acc, extract(a, i, i));
    return acc;
}

/// SMT-LIB 2.6 defines `concat` for two operands only.
std::string ExprEmitter::emitConcat(const ir::ExprPtr& e) {
    if (e->args.empty())
        throw std::runtime_error("empty Concat in IR");
    std::string acc = emit(e->args.back());
    for (size_t i = e->args.size() - 1; i-- > 0;)
        acc = call("concat", emit(e->args[i]), acc);
    return acc;
}

// --- Conversions between integers and reals ----------------------------------------

std::string ExprEmitter::declareAux(const std::string& name, std::string sort) {
    std::string symbol = syms_.alloc(name);
    auxDecls_.push_back({symbol, std::move(sort)});
    return symbol;
}

std::string ExprEmitter::emitIntToReal(const ir::ExprPtr& e) {
    const std::string u = "(ubv_to_int " + emit(e->args[0]) + ")";
    if (!e->args[0]->sort.isSigned)
        return "(to_real " + u + ")";
    const uint32_t w = e->args[0]->sort.width;
    return "(to_real (ite (>= " + u + " " + pow2DecimalString(w - 1) + ") (- " + u + " " +
           pow2DecimalString(w) + ") " + u + "))";
}

std::string ExprEmitter::emitRealToInt(const ir::ExprPtr& e) {
    const std::string real = emit(e->args[0]);
    const uint32_t width = e->sort.width;
    const auto [it, isNew] = bridgeMemo_.try_emplace(BridgeKey{e->op, real});
    CachedBridge& bridge = it->second;
    if (isNew) {
        bridge.intSymbol = declareAux("__r2i_k_" + nextAuxSuffix(), "Int");
        constrainRealToInt(e->op, real, bridge.intSymbol);
    }
    if (bridge.widestWidth < width) {
        bridge.widestBv = intToBV(bridge.intSymbol, width);
        bridge.widestWidth = width;
    }
    return resizeBV(bridge.widestBv, bridge.widestWidth, width, /*isSigned=*/false);
}

/// Defines the integer `intSymbol` as `real`, truncated toward zero or rounded half away from zero.
void ExprEmitter::constrainRealToInt(Op op, const std::string& r, const std::string& intSymbol) {
    const std::string kr = "(to_real " + intSymbol + ")";
    const std::string ifNonNegative = "(=> (>= " + r + " 0.0) ";
    const std::string ifNegative = "(=> (< " + r + " 0.0) ";
    if (op == Op::RealToIntTrunc) {
        auxConstraints_.push_back(ifNonNegative + "(and (<= " + kr + " " + r + ") (< " + r +
                                  " (+ " + kr + " 1.0))))");
        auxConstraints_.push_back(ifNegative + "(and (< (- " + kr + " 1.0) " + r + ") (<= " + r +
                                  " " + kr + ")))");
        return;
    }
    const std::string below = "(- " + kr + " (/ 1.0 2.0))";
    const std::string above = "(+ " + kr + " (/ 1.0 2.0))";
    auxConstraints_.push_back(ifNonNegative + "(and (<= " + below + " " + r + ") (< " + r + " " +
                              above + ")))");
    auxConstraints_.push_back(ifNegative + "(and (< " + below + " " + r + ") (<= " + r + " " +
                              above + ")))");
}

/// The low `width` bits of an integer, stated linearly: `k = q * 2^width + bv`. The quotient is left
/// out where it is 0, which makes the query much easier to solve.
std::string ExprEmitter::intToBV(const std::string& intSymbol, uint32_t width) {
    const std::string suffix = nextAuxSuffix();
    const std::string res = syms_.alloc("__r2i_bv_" + suffix);
    const std::string q = syms_.alloc("__r2i_q_" + suffix);
    auxDecls_.push_back({res, formatSort(ir::Sort::bv(width, false))});
    auxDecls_.push_back({q, "Int"});
    const std::string modulus = pow2DecimalString(width);
    const std::string low = "(ubv_to_int " + res + ")";
    auxConstraints_.push_back("(ite (and (<= 0 " + intSymbol + ") (< " + intSymbol + " " + modulus +
                              ")) (= " + intSymbol + " " + low + ") (= " + intSymbol + " (+ (* " +
                              q + " " + modulus + ") " + low + ")))");
    return res;
}

} // namespace formalrnm::smt
