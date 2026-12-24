// SPDX-License-Identifier: MIT
#include "smt_exporter.hpp"

#include "coi.hpp"
#include "ir_simplify.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <functional>
#include <ostream>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace formalrnm {

const char* toString(SmtFormat fmt) {
    switch (fmt) {
        case SmtFormat::Smt2: return "smt2";
        case SmtFormat::Vmt: return "vmt";
        case SmtFormat::Chc: return "chc";
    }
    return "?";
}

SmtFormat parseSmtFormat(std::string_view name) {
    std::string lower;
    lower.reserve(name.size());
    for (unsigned char c : name)
        lower.push_back(static_cast<char>(std::tolower(c)));
    if (lower == "smt2" || lower == "smtlib2" || lower == "smt-lib2")
        return SmtFormat::Smt2;
    if (lower == "vmt")
        return SmtFormat::Vmt;
    if (lower == "chc" || lower == "horn" || lower == "chc-smt2")
        return SmtFormat::Chc;
    throw std::invalid_argument("unknown SMT export format '" + std::string(name) +
                                "' (expected 'smt2', 'vmt', or 'chc')");
}

namespace {

bool isSimpleSmtChar(unsigned char c) {
    if (std::isalnum(c))
        return true;
    switch (c) {
        case '~':
        case '!':
        case '@':
        case '$':
        case '%':
        case '^':
        case '&':
        case '*':
        case '_':
        case '-':
        case '+':
        case '=':
        case '<':
        case '>':
        case '.':
        case '?':
        case '/':
            return true;
        default:
            return false;
    }
}

bool isReservedSmtWord(std::string_view s) {
    static const std::unordered_set<std::string_view> kReserved = {
        "BINARY",   "DECIMAL",   "HEXADECIMAL", "NUMERAL",     "STRING",      "_",
        "!",        "as",        "let",         "exists",      "forall",      "match",
        "par",      "assert",    "check-sat",   "declare-fun", "declare-const",
        "define-fun", "exit",    "get-model",   "set-info",    "set-logic",   "set-option",
        "true",     "false",     "not",         "and",         "or",          "xor",
        "ite",      "distinct",  "Bool",        "Int",         "Real",        "BitVec",
        "div",      "mod",       "abs",         "to_real",     "to_int",      "is_int",
        "concat",   "extract",   "bvnot",       "bvneg",       "bvand",       "bvor",
        "bvxor",    "bvadd",     "bvsub",       "bvmul",       "bvudiv",      "bvsdiv",
        "bvurem",   "bvsrem",    "bvshl",       "bvlshr",      "bvashr",      "bvult",
        "bvule",    "bvugt",     "bvuge",       "bvslt",       "bvsle",       "bvsgt",
        "bvsge",    "ubv_to_int", "sbv_to_int", "bv2int",      "bv2nat",      "zero_extend",
        "sign_extend",
    };
    return kReserved.contains(s);
}

std::string quoteSym(std::string_view raw) {
    if (raw.empty())
        return "|_|";
    bool simple = !std::isdigit(static_cast<unsigned char>(raw[0])) && !isReservedSmtWord(raw);
    if (simple) {
        for (unsigned char c : raw) {
            if (!isSimpleSmtChar(c)) {
                simple = false;
                break;
            }
        }
    }
    if (simple)
        return std::string(raw);
    std::string out;
    out.reserve(raw.size() + 2);
    out.push_back('|');
    for (char c : raw)
        out.push_back((c == '|' || c == '\\') ? '_' : c);
    out.push_back('|');
    return out;
}

std::string formatSort(const ir::Sort& s) {
    if (s.isReal())
        return "Real";
    return "(_ BitVec " + std::to_string(s.width) + ")";
}

std::string pow2DecimalString(uint32_t width) {
    constexpr uint32_t kBase = 1'000'000'000u;
    std::vector<uint32_t> limbs{1u};
    uint32_t rem = width;
    while (rem > 0) {
        uint32_t shift = rem >= 30 ? 30u : rem;
        uint64_t carry = 0;
        for (uint32_t& limb : limbs) {
            uint64_t val = (static_cast<uint64_t>(limb) << shift) + carry;
            limb = static_cast<uint32_t>(val % kBase);
            carry = val / kBase;
        }
        while (carry > 0) {
            limbs.push_back(static_cast<uint32_t>(carry % kBase));
            carry /= kBase;
        }
        rem -= shift;
    }
    std::string out = std::to_string(limbs.back());
    for (size_t i = limbs.size() - 1; i-- > 0;) {
        std::string chunk = std::to_string(limbs[i]);
        out.append(9 - chunk.size(), '0');
        out.append(chunk);
    }
    return out;
}

std::string formatUnsignedRealToken(std::string_view tok) {
    // Expand scientific notation (e.g. "1.5e-05" or "2e+3") to exact decimal.
    auto ePos = tok.find_first_of("eE");
    if (ePos != std::string_view::npos) {
        std::string_view mant = tok.substr(0, ePos);
        int exp = std::stoi(std::string(tok.substr(ePos + 1)));
        auto dotPos = mant.find('.');
        int fracDigits = 0;
        std::string digits;
        if (dotPos != std::string_view::npos) {
            fracDigits = static_cast<int>(mant.size() - dotPos - 1);
            digits = std::string(mant.substr(0, dotPos)) + std::string(mant.substr(dotPos + 1));
        } else {
            digits = std::string(mant);
        }
        int decPos = static_cast<int>(digits.size()) - fracDigits + exp;
        std::string out;
        if (decPos <= 0) {
            out += "0.";
            out.append(static_cast<size_t>(-decPos), '0');
            out += digits;
        } else if (decPos >= static_cast<int>(digits.size())) {
            out += digits;
            out.append(static_cast<size_t>(decPos - static_cast<int>(digits.size())), '0');
            out += ".0";
        } else {
            out += digits.substr(0, static_cast<size_t>(decPos));
            out.push_back('.');
            out += digits.substr(static_cast<size_t>(decPos));
        }
        return out;
    }

    std::string s(tok);
    if (s.empty())
        return "0.0";
    auto dot = s.find('.');
    if (dot == std::string::npos)
        return s + ".0";
    if (dot == 0)
        s.insert(s.begin(), '0');
    if (s.back() == '.')
        s.push_back('0');
    return s;
}

std::string formatRealLiteral(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
        text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
        text.remove_suffix(1);
    if (text.empty())
        return "0.0";

    bool neg = false;
    if (text.front() == '-') {
        neg = true;
        text.remove_prefix(1);
    } else if (text.front() == '+') {
        text.remove_prefix(1);
    }

    std::string pos;
    auto slash = text.find('/');
    if (slash != std::string_view::npos) {
        std::string_view num = text.substr(0, slash);
        std::string_view den = text.substr(slash + 1);
        while (!num.empty() && std::isspace(static_cast<unsigned char>(num.back())))
            num.remove_suffix(1);
        while (!den.empty() && std::isspace(static_cast<unsigned char>(den.front())))
            den.remove_prefix(1);
        if (!den.empty() && den.front() == '-') {
            neg = !neg;
            den.remove_prefix(1);
        }
        pos = "(/ " + formatUnsignedRealToken(num) + " " + formatUnsignedRealToken(den) + ")";
    } else {
        pos = formatUnsignedRealToken(text);
    }

    return neg ? ("(- " + pos + ")") : pos;
}

std::string formatBvLiteral(const std::vector<bool>& bitsLsbFirst, uint32_t width) {
    if (width == 0)
        throw std::runtime_error("cannot emit 0-bit BitVec literal in SMT-LIB2");
    if (width >= 8 && (width % 4 == 0)) {
        static constexpr char kHex[] = "0123456789abcdef";
        std::string out = "#x";
        out.reserve(2 + width / 4);
        for (uint32_t nibble = width / 4; nibble-- > 0;) {
            uint32_t lo = nibble * 4;
            uint32_t val = 0;
            for (uint32_t b = 0; b < 4; ++b) {
                uint32_t idx = lo + b;
                if (idx < bitsLsbFirst.size() && bitsLsbFirst[idx])
                    val |= (1u << b);
            }
            out.push_back(kHex[val]);
        }
        return out;
    }

    std::string out = "#b";
    out.reserve(2 + width);
    for (uint32_t i = width; i-- > 0;)
        out.push_back((i < bitsLsbFirst.size() && bitsLsbFirst[i]) ? '1' : '0');
    return out;
}

std::string formatBvZero(uint32_t width) {
    std::vector<bool> zeros(width, false);
    return formatBvLiteral(zeros, width);
}

std::string formatBvAllOnes(uint32_t width) {
    std::vector<bool> ones(width, true);
    return formatBvLiteral(ones, width);
}

bool isNonZeroConstBV(const ir::ExprPtr& e) {
    if (!e || e->op != ir::Op::ConstBV)
        return false;
    for (bool bit : e->bits()) {
        if (bit)
            return true;
    }
    return false;
}

bool isNonZeroConstReal(const ir::ExprPtr& e) {
    if (!e || e->op != ir::Op::ConstReal || e->text().empty())
        return false;
    if (auto r = ir::parseSmallReal(e->text()))
        return r->num != 0;
    for (char c : e->text()) {
        if (c >= '1' && c <= '9')
            return true;
        if (c == 'e' || c == 'E' || c == '/')
            break;
    }
    return false;
}

std::string joinAnd(const std::vector<std::string>& terms) {
    std::vector<std::string> filtered;
    filtered.reserve(terms.size());
    for (const auto& t : terms) {
        if (t == "false")
            return "false";
        if (t != "true")
            filtered.push_back(t);
    }
    if (filtered.empty())
        return "true";
    if (filtered.size() == 1)
        return filtered[0];
    std::string out = "(and";
    for (const auto& t : filtered) {
        out.push_back(' ');
        out += t;
    }
    out.push_back(')');
    return out;
}

std::string joinOr(const std::vector<std::string>& terms) {
    std::vector<std::string> filtered;
    filtered.reserve(terms.size());
    for (const auto& t : terms) {
        if (t == "true")
            return "true";
        if (t != "false")
            filtered.push_back(t);
    }
    if (filtered.empty())
        return "false";
    if (filtered.size() == 1)
        return filtered[0];
    std::string out = "(or";
    for (const auto& t : filtered) {
        out.push_back(' ');
        out += t;
    }
    out.push_back(')');
    return out;
}

struct LogicFeatures {
    bool hasBV = false;
    bool hasReal = false;
    bool hasBridge = false;
    bool hasNonlinearReal = false;
};

void scanExprFeatures(const ir::ExprPtr& e, bool boolCtx, LogicFeatures& f,
                      std::unordered_set<const ir::Expr*>& visitedVal,
                      std::unordered_set<const ir::Expr*>& visitedBool) {
    if (!e)
        return;
    auto& visited = boolCtx ? visitedBool : visitedVal;
    if (!visited.insert(e.get()).second)
        return;

    using ir::Op;
    if (e->sort.isReal())
        f.hasReal = true;

    if (e->op == Op::IntToReal || e->op == Op::RealToIntRound || e->op == Op::RealToIntTrunc) {
        f.hasBridge = true;
        f.hasBV = true;
        f.hasReal = true;
    }

    if (e->sort.isReal()) {
        if (e->op == Op::Mul && e->args.size() == 2 &&
            e->args[0]->op != Op::ConstReal && e->args[1]->op != Op::ConstReal) {
            f.hasNonlinearReal = true;
        }
        if (e->op == Op::Div && e->args.size() == 2 && e->args[1]->op != Op::ConstReal) {
            f.hasNonlinearReal = true;
        }
    }

    switch (e->op) {
        case Op::ConstReal:
            f.hasReal = true;
            return;
        case Op::ConstBV:
            if (!(boolCtx && e->sort.width == 1))
                f.hasBV = true;
            return;
        case Op::Var:
            if (e->sort.isBV())
                f.hasBV = true;
            return;
        case Op::LogNot:
        case Op::LogAnd:
        case Op::LogOr:
            if (!boolCtx)
                f.hasBV = true;
            for (const auto& a : e->args)
                scanExprFeatures(a, /*boolCtx=*/true, f, visitedVal, visitedBool);
            return;
        case Op::Eq:
        case Op::Ne:
        case Op::Lt:
        case Op::Le:
        case Op::Gt:
        case Op::Ge:
            if (!boolCtx)
                f.hasBV = true;
            for (const auto& a : e->args)
                scanExprFeatures(a, /*boolCtx=*/false, f, visitedVal, visitedBool);
            return;
        case Op::Ite:
            if (e->sort.isBV() && !boolCtx)
                f.hasBV = true;
            if (!e->args.empty())
                scanExprFeatures(e->args[0], /*boolCtx=*/true, f, visitedVal, visitedBool);
            for (size_t i = 1; i < e->args.size(); ++i)
                scanExprFeatures(e->args[i], /*boolCtx=*/false, f, visitedVal, visitedBool);
            return;
        default:
            if (e->sort.isBV())
                f.hasBV = true;
            for (const auto& a : e->args)
                scanExprFeatures(a, /*boolCtx=*/false, f, visitedVal, visitedBool);
            return;
    }
}

std::string detectLogic(const ir::TransitionSystem& ts, const SmtExportOptions& options) {
    if (!options.logic.empty())
        return options.logic;
    if (options.format == SmtFormat::Chc)
        return "HORN";

    LogicFeatures f;
    std::unordered_set<const ir::Expr*> visitedVal;
    std::unordered_set<const ir::Expr*> visitedBool;
    for (const auto& sig : ts.signals) {
        if (sig.sort.isReal())
            f.hasReal = true;
        else
            f.hasBV = true;
        scanExprFeatures(sig.def, /*boolCtx=*/false, f, visitedVal, visitedBool);
        scanExprFeatures(sig.init, /*boolCtx=*/false, f, visitedVal, visitedBool);
        scanExprFeatures(sig.next, /*boolCtx=*/false, f, visitedVal, visitedBool);
    }
    for (const auto& p : ts.properties) {
        if (!options.includeAssumes && p.kind == ir::Property::Kind::Assume)
            continue;
        scanExprFeatures(p.enable, /*boolCtx=*/true, f, visitedVal, visitedBool);
        scanExprFeatures(p.antecedent, /*boolCtx=*/true, f, visitedVal, visitedBool);
        scanExprFeatures(p.cond, /*boolCtx=*/true, f, visitedVal, visitedBool);
    }

    if (f.hasBridge || (f.hasBV && f.hasReal))
        return "ALL";
    if (f.hasReal)
        return f.hasNonlinearReal ? "QF_NRA" : "QF_LRA";
    return "QF_BV";
}

/// Allocates collision-free quoted SMT-LIB2 identifiers.
class SymbolAllocator {
public:
    void reserve(const std::string& quoted) { used_.insert(quoted); }

    std::string alloc(std::string_view preferredRaw) {
        std::string cand = quoteSym(preferredRaw);
        if (used_.insert(cand).second)
            return cand;
        for (uint64_t suffix = 1;; ++suffix) {
            std::string alt = quoteSym(std::string(preferredRaw) + "_" + std::to_string(suffix));
            if (used_.insert(alt).second)
                return alt;
        }
    }

private:
    std::unordered_set<std::string> used_;
};

/// Topological partition of `SignalKind::Wire` signals into acyclic wires (in dependency
/// order) and any remaining cyclic wires (only possible in hand-crafted cyclic IR).
struct WireOrder {
    std::vector<ir::SignalId> acyclic;
    std::unordered_set<ir::SignalId> cyclicSet;
    std::vector<ir::SignalId> cyclic;
};

void collectWireDeps(const ir::ExprPtr& e, const ir::TransitionSystem& ts,
                     std::unordered_set<ir::SignalId>& deps,
                     std::unordered_set<const ir::Expr*>& visited) {
    if (!e || !visited.insert(e.get()).second)
        return;
    if (e->op == ir::Op::Var) {
        ir::SignalId id = e->var();
        if (id < ts.signals.size() && ts.signals[id].kind == ir::SignalKind::Wire &&
            ts.signals[id].def) {
            deps.insert(id);
        }
        return;
    }
    for (const auto& a : e->args)
        collectWireDeps(a, ts, deps, visited);
}

WireOrder computeWireOrder(const ir::TransitionSystem& ts) {
    WireOrder out;
    std::vector<ir::SignalId> wires;
    std::unordered_map<ir::SignalId, std::unordered_set<ir::SignalId>> deps;
    std::unordered_map<ir::SignalId, std::vector<ir::SignalId>> revDeps;
    std::unordered_map<ir::SignalId, size_t> indeg;

    for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
        if (ts.signals[id].kind == ir::SignalKind::Wire && ts.signals[id].def) {
            wires.push_back(id);
            std::unordered_set<const ir::Expr*> visited;
            collectWireDeps(ts.signals[id].def, ts, deps[id], visited);
            indeg[id] = deps[id].size();
            for (ir::SignalId d : deps[id])
                revDeps[d].push_back(id);
        }
    }

    std::vector<ir::SignalId> queue;
    for (ir::SignalId w : wires) {
        if (indeg[w] == 0)
            queue.push_back(w);
    }
    size_t head = 0;
    while (head < queue.size()) {
        ir::SignalId u = queue[head++];
        out.acyclic.push_back(u);
        for (ir::SignalId v : revDeps[u]) {
            if (--indeg[v] == 0)
                queue.push_back(v);
        }
    }

    if (out.acyclic.size() < wires.size()) {
        std::unordered_set<ir::SignalId> done(out.acyclic.begin(), out.acyclic.end());
        for (ir::SignalId w : wires) {
            if (!done.contains(w)) {
                out.cyclicSet.insert(w);
                out.cyclic.push_back(w);
            }
        }
    }
    return out;
}

/// Counts how many parent nodes reference each `ir::Expr*` across a set of roots.
void countExprRefs(const ir::ExprPtr& e, std::unordered_map<const ir::Expr*, uint32_t>& counts) {
    if (!e)
        return;
    uint32_t& c = counts[e.get()];
    ++c;
    if (c > 1)
        return; // Already traversed children.
    for (const auto& a : e->args)
        countExprRefs(a, counts);
}

/// Shared IR expression emitter supporting both global `define-fun` DAG sharing
/// (for `Smt2` and `Vmt`) and scoped level-grouped `let` DAG sharing (for `Chc`).
class SmtExprEmitter {
public:
    struct VarDecl {
        std::string name;
        std::string sort;
    };

    struct FunDef {
        std::string name;
        std::string sort;
        std::string body;
    };

    struct LetBinding {
        std::string name;
        std::string expr;
        uint32_t level = 0;
    };

    using VarLookupFn = std::function<std::string(ir::SignalId)>;

    SmtExprEmitter(const ir::TransitionSystem& ts, SymbolAllocator& syms, VarLookupFn varLookup,
                   bool useLetBindings, std::string auxSuffix) :
        ts_(ts),
        syms_(syms),
        varLookup_(std::move(varLookup)),
        useLetBindings_(useLetBindings),
        auxSuffix_(std::move(auxSuffix)) {}

    /// Pre-computes reference counts over a root expression so shared DAG nodes
    /// are automatically hoisted to `define-fun` or `let` bindings.
    void registerRoot(const ir::ExprPtr& root) { countExprRefs(root, refCounts_); }

    /// Appends a named `define-fun` in exact topological order alongside hoisted helpers.
    void addNamedDef(std::string name, std::string sort, std::string body) {
        defs_.push_back({std::move(name), std::move(sort), std::move(body)});
    }

    /// Optional callback for expanding acyclic wires inline (used by CHC mode).
    void setInlineWireLookup(std::function<ir::ExprPtr(ir::SignalId)> fn) {
        inlineWireLookup_ = std::move(fn);
    }

    std::string emit(const ir::ExprPtr& e) {
        if (!e)
            throw std::runtime_error("null IR expression encountered during SMT export");

        if (auto it = memo_.find(e.get()); it != memo_.end()) {
            noteLetRef(it->second);
            return it->second;
        }

        uint32_t prevMaxChildLevel = curMaxLetLevel_;
        curMaxLetLevel_ = 0;
        std::string raw = emitUncached(e);
        uint32_t myLevel = curMaxLetLevel_;

        const bool isLeaf = (e->op == ir::Op::ConstBV || e->op == ir::Op::ConstReal ||
                             e->op == ir::Op::Var);
        const bool isShared = !isLeaf && (refCounts_[e.get()] > 1);

        std::string result = raw;
        if (isShared) {
            std::string alias = syms_.alloc("_e" + std::to_string(helperCounter_++) + auxSuffix_);
            if (useLetBindings_) {
                uint32_t lvl = myLevel + 1;
                lets_.push_back({alias, std::move(raw), lvl});
                letLevel_[alias] = lvl;
                myLevel = lvl;
            } else {
                defs_.push_back({alias, formatSort(e->sort), std::move(raw)});
            }
            result = std::move(alias);
        }

        curMaxLetLevel_ = std::max(prevMaxChildLevel, myLevel);
        memo_.emplace(e.get(), result);
        return result;
    }

    /// Emits `e` as a native SMT-LIB2 `Bool` expression (avoids redundant `bv1` ite wrapping
    /// for comparisons and logical operators, hoisting shared boolean nodes as `Bool`).
    std::string emitBool(const ir::ExprPtr& e) {
        if (!e)
            throw std::runtime_error("null IR expression encountered during SMT export");

        if (auto it = boolMemo_.find(e.get()); it != boolMemo_.end()) {
            noteLetRef(it->second);
            return it->second;
        }
        if (auto it = memo_.find(e.get()); it != memo_.end()) {
            noteLetRef(it->second);
            return valueToBool(it->second, e->sort);
        }

        if (e->op == ir::Op::ConstBV && e->sort.width == 1) {
            auto b = e->constBool();
            return (b && *b) ? "true" : "false";
        }

        using ir::Op;
        const bool isNativeBoolOp =
            (e->op == Op::LogNot || e->op == Op::LogAnd || e->op == Op::LogOr ||
             e->op == Op::RedAnd || e->op == Op::RedOr || e->op == Op::Eq || e->op == Op::Ne ||
             e->op == Op::Lt || e->op == Op::Le || e->op == Op::Gt || e->op == Op::Ge);
        if (!isNativeBoolOp)
            return valueToBool(emit(e), e->sort);

        uint32_t prevMaxChildLevel = curMaxLetLevel_;
        curMaxLetLevel_ = 0;

        std::string raw;
        switch (e->op) {
            case Op::LogNot:
                raw = "(not " + emitBool(e->args[0]) + ")";
                break;
            case Op::LogAnd: {
                std::string a = emitBool(e->args[0]);
                std::string b = emitBool(e->args[1]);
                raw = joinAnd({a, b});
                break;
            }
            case Op::LogOr: {
                std::string a = emitBool(e->args[0]);
                std::string b = emitBool(e->args[1]);
                raw = joinOr({a, b});
                break;
            }
            case Op::RedAnd: {
                std::string a = emit(e->args[0]);
                raw = "(= " + a + " " + formatBvAllOnes(e->args[0]->sort.width) + ")";
                break;
            }
            case Op::RedOr: {
                std::string a = emit(e->args[0]);
                raw = "(not (= " + a + " " + formatBvZero(e->args[0]->sort.width) + "))";
                break;
            }
            case Op::Eq:
            case Op::Ne:
            case Op::Lt:
            case Op::Le:
            case Op::Gt:
            case Op::Ge:
                raw = emitCompareBool(e);
                break;
            default:
                break;
        }

        uint32_t myLevel = curMaxLetLevel_;
        std::string result = raw;
        if (refCounts_[e.get()] > 1) {
            std::string alias = syms_.alloc("_b" + std::to_string(helperCounter_++) + auxSuffix_);
            if (useLetBindings_) {
                uint32_t lvl = myLevel + 1;
                lets_.push_back({alias, std::move(raw), lvl});
                letLevel_[alias] = lvl;
                myLevel = lvl;
            } else {
                defs_.push_back({alias, "Bool", std::move(raw)});
            }
            result = std::move(alias);
        }

        curMaxLetLevel_ = std::max(prevMaxChildLevel, myLevel);
        boolMemo_.emplace(e.get(), result);
        return result;
    }

    std::string emitPropertyHolds(const ir::Property& prop) {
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

    std::string emitPropertyViolation(const ir::Property& prop) {
        std::string notCond = "(not " + emitBool(prop.cond) + ")";
        if (!prop.enable)
            return notCond;
        std::string en = emitBool(prop.enable);
        return joinAnd({en, notCond});
    }

    std::string emitCoverHit(const ir::Property& prop) {
        std::vector<std::string> parts;
        if (prop.enable)
            parts.push_back(emitBool(prop.enable));
        if (prop.antecedent)
            parts.push_back(emitBool(prop.antecedent));
        parts.push_back(emitBool(prop.cond));
        return joinAnd(parts);
    }

    /// Wraps `body` in level-grouped `(let (...) ...)` bindings (for CHC clauses).
    std::string wrapWithLets(std::string body) const {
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

    const std::vector<VarDecl>& auxDecls() const { return auxDecls_; }
    const std::vector<FunDef>& helperDefs() const { return defs_; }
    const std::vector<std::string>& auxConstraints() const { return auxConstraints_; }
    const std::unordered_set<ir::SignalId>& usedSignals() const { return usedSignals_; }

private:
    struct BridgeKey {
        ir::Op op;
        std::string argTerm;
        bool operator==(const BridgeKey&) const = default;
    };

    struct BridgeKeyHash {
        size_t operator()(const BridgeKey& k) const noexcept {
            size_t h = std::hash<uint8_t>{}(static_cast<uint8_t>(k.op));
            return h ^ (std::hash<std::string>{}(k.argTerm) + 0x9e3779b97f4a7c15ULL + (h << 6) +
                        (h >> 2));
        }
    };

    struct CachedBridge {
        std::string kInt;
        uint32_t widestWidth = 0;
        std::string widestBv;
    };

    void noteLetRef(const std::string& sym) {
        if (!useLetBindings_)
            return;
        if (auto it = letLevel_.find(sym); it != letLevel_.end())
            curMaxLetLevel_ = std::max(curMaxLetLevel_, it->second);
    }

    static std::string valueToBool(const std::string& term, const ir::Sort& sort) {
        if (sort.isReal())
            return "(not (= " + term + " 0.0))";
        if (sort.width == 1)
            return "(= " + term + " #b1)";
        return "(not (= " + term + " " + formatBvZero(sort.width) + "))";
    }

    static std::string bv1FromBool(const std::string& b) {
        if (b == "true")
            return "#b1";
        if (b == "false")
            return "#b0";
        return "(ite " + b + " #b1 #b0)";
    }

    std::string resizeBV(const std::string& a, uint32_t srcW, uint32_t targetW, bool isSigned) {
        if (srcW == targetW)
            return a;
        if (targetW < srcW)
            return "((_ extract " + std::to_string(targetW - 1) + " 0) " + a + ")";
        uint32_t diff = targetW - srcW;
        return std::string("((_ ") + (isSigned ? "sign_extend " : "zero_extend ") +
               std::to_string(diff) + ") " + a + ")";
    }

    std::string linearIntToBV(const std::string& kSym, uint32_t width) {
        std::string idx = std::to_string(auxCounter_++) + auxSuffix_;
        std::string res = syms_.alloc("__r2i_bv_" + idx);
        std::string q = syms_.alloc("__r2i_q_" + idx);
        auxDecls_.push_back({res, formatSort(ir::Sort::bv(width, false))});
        auxDecls_.push_back({q, "Int"});

        std::string modStr = pow2DecimalString(width);
        auxConstraints_.push_back("(= " + kSym + " (+ (* " + q + " " + modStr +
                                  ") (ubv_to_int " + res + ")))");
        return res;
    }

    std::string emitCompareBool(const ir::ExprPtr& e) {
        using ir::Op;
        std::string a = emit(e->args[0]);
        std::string b = emit(e->args[1]);
        if (e->op == Op::Eq)
            return "(= " + a + " " + b + ")";
        if (e->op == Op::Ne)
            return "(not (= " + a + " " + b + "))";

        if (e->args[0]->sort.isReal()) {
            const char* opStr = (e->op == Op::Lt)   ? "<"
                                : (e->op == Op::Le) ? "<="
                                : (e->op == Op::Gt) ? ">"
                                                    : ">=";
            return std::string("(") + opStr + " " + a + " " + b + ")";
        }

        const bool isSigned = e->args[0]->sort.isSigned;
        const char* opStr = nullptr;
        if (isSigned) {
            opStr = (e->op == Op::Lt)   ? "bvslt"
                    : (e->op == Op::Le) ? "bvsle"
                    : (e->op == Op::Gt) ? "bvsgt"
                                        : "bvsge";
        } else {
            opStr = (e->op == Op::Lt)   ? "bvult"
                    : (e->op == Op::Le) ? "bvule"
                    : (e->op == Op::Gt) ? "bvugt"
                                        : "bvuge";
        }
        return std::string("(") + opStr + " " + a + " " + b + ")";
    }

    std::string emitUncached(const ir::ExprPtr& e) {
        using ir::Op;
        switch (e->op) {
            case Op::ConstBV:
                return formatBvLiteral(e->bits(), e->sort.width);

            case Op::ConstReal:
                return formatRealLiteral(e->text());

            case Op::Var: {
                ir::SignalId id = e->var();
                if (inlineWireLookup_) {
                    if (ir::ExprPtr def = inlineWireLookup_(id)) {
                        if (auto it = wireMemo_.find(id); it != wireMemo_.end()) {
                            noteLetRef(it->second);
                            return it->second;
                        }
                        uint32_t prevMax = curMaxLetLevel_;
                        curMaxLetLevel_ = 0;
                        std::string body = emit(def);
                        uint32_t lvl = curMaxLetLevel_ + 1;
                        std::string alias = syms_.alloc("_w_" + ts_.signals[id].name + auxSuffix_);
                        lets_.push_back({alias, std::move(body), lvl});
                        letLevel_[alias] = lvl;
                        wireMemo_.emplace(id, alias);
                        curMaxLetLevel_ = std::max(prevMax, lvl);
                        return alias;
                    }
                }
                usedSignals_.insert(id);
                return varLookup_(id);
            }

            case Op::BitNot:
                return "(bvnot " + emit(e->args[0]) + ")";

            case Op::Neg: {
                std::string a = emit(e->args[0]);
                return e->sort.isReal() ? ("(- " + a + ")") : ("(bvneg " + a + ")");
            }

            case Op::LogNot:
                return bv1FromBool("(not " + emitBool(e->args[0]) + ")");

            case Op::RedAnd: {
                std::string a = emit(e->args[0]);
                return bv1FromBool("(= " + a + " " + formatBvAllOnes(e->args[0]->sort.width) + ")");
            }

            case Op::RedOr: {
                std::string a = emit(e->args[0]);
                return bv1FromBool("(not (= " + a + " " + formatBvZero(e->args[0]->sort.width) +
                                   "))");
            }

            case Op::RedXor: {
                std::string a = emit(e->args[0]);
                uint32_t w = e->args[0]->sort.width;
                std::string acc = "((_ extract 0 0) " + a + ")";
                for (uint32_t i = 1; i < w; ++i) {
                    std::string bit =
                        "((_ extract " + std::to_string(i) + " " + std::to_string(i) + ") " + a +
                        ")";
                    acc = "(bvxor " + acc + " " + bit + ")";
                }
                return acc;
            }

            case Op::Add: {
                std::string a = emit(e->args[0]);
                std::string b = emit(e->args[1]);
                return (e->sort.isReal() ? "(+ " : "(bvadd ") + a + " " + b + ")";
            }

            case Op::Sub: {
                std::string a = emit(e->args[0]);
                std::string b = emit(e->args[1]);
                return (e->sort.isReal() ? "(- " : "(bvsub ") + a + " " + b + ")";
            }

            case Op::Mul: {
                std::string a = emit(e->args[0]);
                std::string b = emit(e->args[1]);
                return (e->sort.isReal() ? "(* " : "(bvmul ") + a + " " + b + ")";
            }

            case Op::Div: {
                std::string a = emit(e->args[0]);
                std::string b = emit(e->args[1]);
                if (e->sort.isReal()) {
                    std::string divExpr = "(/ " + a + " " + b + ")";
                    if (isNonZeroConstReal(e->args[1]))
                        return divExpr;
                    std::string undef =
                        syms_.alloc("__rdiv0_" + std::to_string(auxCounter_++) + auxSuffix_);
                    auxDecls_.push_back({undef, "Real"});
                    return "(ite (= " + b + " 0.0) " + undef + " " + divExpr + ")";
                }
                std::string divExpr =
                    std::string(e->sort.isSigned ? "(bvsdiv " : "(bvudiv ") + a + " " + b + ")";
                if (isNonZeroConstBV(e->args[1]))
                    return divExpr;
                uint32_t w = e->args[0]->sort.width;
                std::string undef =
                    syms_.alloc("__div0_" + std::to_string(auxCounter_++) + auxSuffix_);
                auxDecls_.push_back({undef, formatSort(ir::Sort::bv(w, false))});
                return "(ite (= " + b + " " + formatBvZero(w) + ") " + undef + " " + divExpr + ")";
            }

            case Op::Mod: {
                std::string a = emit(e->args[0]);
                std::string b = emit(e->args[1]);
                std::string remExpr =
                    std::string(e->sort.isSigned ? "(bvsrem " : "(bvurem ") + a + " " + b + ")";
                if (isNonZeroConstBV(e->args[1]))
                    return remExpr;
                uint32_t w = e->args[0]->sort.width;
                std::string undef =
                    syms_.alloc("__mod0_" + std::to_string(auxCounter_++) + auxSuffix_);
                auxDecls_.push_back({undef, formatSort(ir::Sort::bv(w, false))});
                return "(ite (= " + b + " " + formatBvZero(w) + ") " + undef + " " + remExpr + ")";
            }

            case Op::BitAnd: {
                std::string a = emit(e->args[0]);
                std::string b = emit(e->args[1]);
                return "(bvand " + a + " " + b + ")";
            }

            case Op::BitOr: {
                std::string a = emit(e->args[0]);
                std::string b = emit(e->args[1]);
                return "(bvor " + a + " " + b + ")";
            }

            case Op::BitXor: {
                std::string a = emit(e->args[0]);
                std::string b = emit(e->args[1]);
                return "(bvxor " + a + " " + b + ")";
            }

            case Op::Shl:
            case Op::LShr:
            case Op::AShr: {
                std::string a = emit(e->args[0]);
                std::string b = emit(e->args[1]);
                const uint32_t aw = e->args[0]->sort.width;
                const uint32_t bw = e->args[1]->sort.width;
                const bool isSignedArithRight =
                    (e->op == Op::AShr) && e->args[0]->sort.isSigned;
                const char* shiftOp = (e->op == Op::Shl)  ? "bvshl"
                                      : isSignedArithRight ? "bvashr"
                                                           : "bvlshr";
                if (bw <= aw) {
                    std::string shAmt = resizeBV(b, bw, aw, /*isSigned=*/false);
                    return std::string("(") + shiftOp + " " + a + " " + shAmt + ")";
                }
                std::string hiBits = "((_ extract " + std::to_string(bw - 1) + " " +
                                     std::to_string(aw) + ") " + b + ")";
                std::string loBits = "((_ extract " + std::to_string(aw - 1) + " 0) " + b + ")";
                std::string shifted = std::string("(") + shiftOp + " " + a + " " + loBits + ")";
                std::string zero = formatBvZero(aw);
                std::string overflowVal = zero;
                if (isSignedArithRight) {
                    std::string msb = "((_ extract " + std::to_string(aw - 1) + " " +
                                      std::to_string(aw - 1) + ") " + a + ")";
                    overflowVal =
                        "(ite (= " + msb + " #b1) " + formatBvAllOnes(aw) + " " + zero + ")";
                }
                return "(ite (not (= " + hiBits + " " + formatBvZero(bw - aw) + ")) " +
                       overflowVal + " " + shifted + ")";
            }

            case Op::Eq:
            case Op::Ne:
            case Op::Lt:
            case Op::Le:
            case Op::Gt:
            case Op::Ge:
                return bv1FromBool(emitCompareBool(e));

            case Op::LogAnd: {
                std::string a = emitBool(e->args[0]);
                std::string b = emitBool(e->args[1]);
                return bv1FromBool(joinAnd({a, b}));
            }

            case Op::LogOr: {
                std::string a = emitBool(e->args[0]);
                std::string b = emitBool(e->args[1]);
                return bv1FromBool(joinOr({a, b}));
            }

            case Op::Ite: {
                std::string c = emitBool(e->args[0]);
                std::string t = emit(e->args[1]);
                std::string f = emit(e->args[2]);
                return "(ite " + c + " " + t + " " + f + ")";
            }

            case Op::Concat: {
                if (e->args.empty())
                    throw std::runtime_error("empty Concat in IR");
                // Binary-nested concat for strict SMT-LIB 2.6 compliance.
                std::string acc = emit(e->args.back());
                for (size_t i = e->args.size() - 1; i-- > 0;)
                    acc = "(concat " + emit(e->args[i]) + " " + acc + ")";
                return acc;
            }

            case Op::Extract:
                return "((_ extract " + std::to_string(e->hi()) + " " + std::to_string(e->lo()) +
                       ") " + emit(e->args[0]) + ")";

            case Op::ZExt:
                return resizeBV(emit(e->args[0]), e->args[0]->sort.width, e->sort.width,
                                /*isSigned=*/false);

            case Op::SExt:
                return resizeBV(emit(e->args[0]), e->args[0]->sort.width, e->sort.width,
                                /*isSigned=*/true);

            case Op::IntToReal: {
                std::string a = emit(e->args[0]);
                std::string u = "(ubv_to_int " + a + ")";
                if (e->args[0]->sort.isSigned) {
                    uint32_t w = e->args[0]->sort.width;
                    std::string modStr = pow2DecimalString(w);
                    std::string halfStr = pow2DecimalString(w - 1);
                    return "(to_real (ite (>= " + u + " " + halfStr + ") (- " + u + " " + modStr +
                           ") " + u + "))";
                }
                return "(to_real " + u + ")";
            }

            case Op::RealToIntTrunc:
            case Op::RealToIntRound: {
                std::string r = emit(e->args[0]);
                BridgeKey key{e->op, r};
                auto it = bridgeMemo_.find(key);
                if (it == bridgeMemo_.end()) {
                    std::string kSym =
                        syms_.alloc("__r2i_k_" + std::to_string(auxCounter_++) + auxSuffix_);
                    auxDecls_.push_back({kSym, "Int"});
                    std::string kr = "(to_real " + kSym + ")";
                    if (e->op == Op::RealToIntTrunc) {
                        auxConstraints_.push_back("(=> (>= " + r + " 0.0) (and (<= " + kr + " " +
                                                  r + ") (< " + r + " (+ " + kr + " 1.0))))");
                        auxConstraints_.push_back("(=> (< " + r + " 0.0) (and (< (- " + kr +
                                                  " 1.0) " + r + ") (<= " + r + " " + kr + ")))");
                    } else {
                        auxConstraints_.push_back(
                            "(=> (>= " + r + " 0.0) (and (<= (- " + kr + " (/ 1.0 2.0)) " + r +
                            ") (< " + r + " (+ " + kr + " (/ 1.0 2.0)))))");
                        auxConstraints_.push_back(
                            "(=> (< " + r + " 0.0) (and (< (- " + kr + " (/ 1.0 2.0)) " + r +
                            ") (<= " + r + " (+ " + kr + " (/ 1.0 2.0)))))");
                    }
                    std::string res = linearIntToBV(kSym, e->sort.width);
                    bridgeMemo_.emplace(std::move(key),
                                        CachedBridge{std::move(kSym), e->sort.width, res});
                    return res;
                }

                if (it->second.widestWidth >= e->sort.width) {
                    if (it->second.widestWidth == e->sort.width)
                        return it->second.widestBv;
                    return "((_ extract " + std::to_string(e->sort.width - 1) + " 0) " +
                           it->second.widestBv + ")";
                }
                std::string res = linearIntToBV(it->second.kInt, e->sort.width);
                it->second.widestWidth = e->sort.width;
                it->second.widestBv = res;
                return res;
            }
        }
        throw std::runtime_error("unsupported IR operator during SMT export");
    }

    const ir::TransitionSystem& ts_;
    SymbolAllocator& syms_;
    VarLookupFn varLookup_;
    std::function<ir::ExprPtr(ir::SignalId)> inlineWireLookup_;
    bool useLetBindings_ = false;
    std::string auxSuffix_;

    std::unordered_map<const ir::Expr*, uint32_t> refCounts_;
    std::unordered_map<const ir::Expr*, std::string> memo_;
    std::unordered_map<const ir::Expr*, std::string> boolMemo_;
    std::unordered_map<ir::SignalId, std::string> wireMemo_;
    std::unordered_map<BridgeKey, CachedBridge, BridgeKeyHash> bridgeMemo_;
    std::unordered_map<std::string, uint32_t> letLevel_;

    std::vector<VarDecl> auxDecls_;
    std::vector<FunDef> defs_;
    std::vector<LetBinding> lets_;
    std::vector<std::string> auxConstraints_;
    std::unordered_set<ir::SignalId> usedSignals_;

    uint64_t helperCounter_ = 0;
    uint64_t auxCounter_ = 0;
    uint32_t curMaxLetLevel_ = 0;
};

struct SelectedTargets {
    std::optional<CoiResult> coi;
    const ir::TransitionSystem* ts = nullptr;
    std::vector<const ir::Property*> targets;
    bool checkingCovers = false;
};

SelectedTargets selectExportTargets(const ir::TransitionSystem& origTs,
                                    const SmtExportOptions& options) {
    SelectedTargets out;
    out.ts = &origTs;

    std::vector<const ir::Property*> selected =
        options.target ? std::vector<const ir::Property*>{options.target}
                       : origTs.selectCheckables(options.property);
    // One export poses one kind of question: violated asserts or, without any, reachable covers.
    if (std::any_of(selected.begin(), selected.end(), [](const ir::Property* p) {
            return p->kind == ir::Property::Kind::Assert;
        })) {
        std::erase_if(selected, [](const ir::Property* p) {
            return p->kind != ir::Property::Kind::Assert;
        });
    }

    if (options.enableCoi && !selected.empty()) {
        out.coi = CoiPruner(origTs).pruneTo(selected);
        out.ts = &out.coi->pruned;
        selected = out.ts->checkables();
    }
    out.targets = std::move(selected);

    out.checkingCovers =
        !out.targets.empty() && out.targets[0]->kind == ir::Property::Kind::Cover;
    return out;
}

// ---------------------------------------------------------------------------
// Format 1: Unrolled BMC SMT-LIB2
// ---------------------------------------------------------------------------
void emitSmt2Bmc(std::ostream& os, const ir::TransitionSystem& ts,
                 const std::vector<const ir::Property*>& targets, bool checkingCovers,
                 const SmtExportOptions& options) {
    if (options.depth == 0)
        throw std::invalid_argument("SMT-LIB2 BMC export requires depth >= 1");

    const std::string logic = detectLogic(ts, options);
    SymbolAllocator syms;

    os << "; Generated by FormalRNM (SMT-LIB2 unrolled BMC export)\n";
    if (!ts.top.empty())
        os << "; Top module: " << ts.top << '\n';
    os << "; Depth: " << options.depth << ' ' << ts.stepName() << "(s), Signals: "
       << ts.signals.size() << ", Properties: " << targets.size() << '\n';
    if (!targets.empty()) {
        os << "; Query semantics: "
           << (checkingCovers
                   ? "SAT = cover witness found within depth; UNSAT = unreachable within depth\n"
                   : "SAT = assertion counterexample found within depth; UNSAT = holds up to depth\n");
    }
    os << "(set-logic " << logic << ")\n\n";

    // Pre-allocate and declare all per-cycle signal variables up front so transition
    // equations at cycle `t` can safely reference `t + 1` state variables.
    std::vector<std::vector<std::string>> cycleSyms(options.depth);
    os << "; --- Signal declarations (" << ts.stepName() << "s 0.." << (options.depth - 1) << ") ---\n";
    for (uint32_t t = 0; t < options.depth; ++t) {
        cycleSyms[t].reserve(ts.signals.size());
        for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
            std::string sym = syms.alloc(ts.signals[id].name + "@" + std::to_string(t));
            os << "(declare-fun " << sym << " () " << formatSort(ts.signals[id].sort) << ")\n";
            cycleSyms[t].push_back(std::move(sym));
        }
    }
    os << '\n';

    std::vector<std::string> goalDisjuncts;
    // A hit at cycle `t` depends only on the assumptions of cycles 0..t, as in the BMC engine.
    // Asserting the assumptions of all cycles would hide hits on traces that cannot be continued
    // to the full depth. `assumesHold` names the conjunction up to the current cycle.
    std::string assumesHold;

    for (uint32_t t = 0; t < options.depth; ++t) {
        SmtExprEmitter em(
            ts, syms, [&](ir::SignalId id) { return cycleSyms[t][id]; },
            /*useLetBindings=*/false, "@" + std::to_string(t));

        // Register all roots evaluated at cycle `t` so shared DAG nodes hoist cleanly.
        for (const auto& sig : ts.signals) {
            if (sig.kind == ir::SignalKind::Wire)
                em.registerRoot(sig.def);
            else if (sig.kind == ir::SignalKind::State) {
                if (t == 0)
                    em.registerRoot(sig.init);
                if (t + 1 < options.depth)
                    em.registerRoot(sig.next);
            }
        }
        if (options.includeAssumes) {
            for (const auto* a : ts.assumes()) {
                em.registerRoot(a->enable);
                em.registerRoot(a->cond);
            }
        }
        for (const auto* p : targets) {
            em.registerRoot(p->enable);
            em.registerRoot(p->antecedent);
            em.registerRoot(p->cond);
        }

        std::vector<std::string> cycleAsserts;

        // Wire definitions and cycle-0 state initializers at cycle `t`.
        for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
            const auto& sig = ts.signals[id];
            if (sig.kind == ir::SignalKind::Wire && sig.def) {
                cycleAsserts.push_back("(= " + cycleSyms[t][id] + " " + em.emit(sig.def) + ")");
            } else if (sig.kind == ir::SignalKind::State && t == 0 && sig.init) {
                cycleAsserts.push_back("(= " + cycleSyms[0][id] + " " + em.emit(sig.init) + ")");
            }
        }

        // Transition equations from cycle `t` -> `t + 1` (evaluated at cycle `t`).
        if (t + 1 < options.depth) {
            for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
                const auto& sig = ts.signals[id];
                if (sig.kind != ir::SignalKind::State)
                    continue;
                if (sig.next) {
                    cycleAsserts.push_back("(= " + cycleSyms[t + 1][id] + " " + em.emit(sig.next) +
                                           ")");
                } else {
                    cycleAsserts.push_back("(= " + cycleSyms[t + 1][id] + " " + cycleSyms[t][id] +
                                           ")");
                }
            }
        }

        std::vector<std::string> assumeTerms;
        if (options.includeAssumes) {
            for (const auto* a : ts.assumes()) {
                std::string h = em.emitPropertyHolds(*a);
                if (h != "true")
                    assumeTerms.push_back(std::move(h));
            }
        }
        std::string assumesDef;
        if (targets.empty()) {
            // No query: the script describes the traces that satisfy every assumption.
            for (auto& h : assumeTerms)
                cycleAsserts.push_back(std::move(h));
        } else if (!assumeTerms.empty()) {
            if (!assumesHold.empty())
                assumeTerms.push_back(assumesHold);
            assumesHold = syms.alloc("assumes_hold@" + std::to_string(t));
            assumesDef = "(define-fun " + assumesHold + " () Bool " + joinAnd(assumeTerms) + ")\n";
        }

        for (const auto* p : targets) {
            std::string g = checkingCovers ? em.emitCoverHit(*p) : em.emitPropertyViolation(*p);
            if (g == "false")
                continue;
            goalDisjuncts.push_back(assumesHold.empty() ? std::move(g) : joinAnd({assumesHold, g}));
        }

        os << "; --- " << (ts.eventDriven ? "Tick " : "Cycle ") << t << " ---\n";
        for (const auto& d : em.auxDecls())
            os << "(declare-fun " << d.name << " () " << d.sort << ")\n";
        for (const auto& def : em.helperDefs())
            os << "(define-fun " << def.name << " () " << def.sort << " " << def.body << ")\n";
        for (const auto& ac : em.auxConstraints())
            os << "(assert " << ac << ")\n";
        os << assumesDef;
        for (const auto& ca : cycleAsserts)
            os << "(assert " << ca << ")\n";
        os << '\n';
    }

    if (!targets.empty()) {
        os << "; --- Property query (" << (checkingCovers ? "cover hit" : "assertion violation")
           << ") ---\n";
        os << "(assert " << joinOr(goalDisjuncts) << ")\n\n";
    }

    if (options.includeCheckSat) {
        os << "(check-sat)\n";
        if (options.includeGetModel)
            os << "(get-model)\n";
        os << "(exit)\n";
    }
}

// ---------------------------------------------------------------------------
// Format 2: VMT Symbolic Transition System (nuXmv / ic3ia)
// ---------------------------------------------------------------------------
void emitVmt(std::ostream& os, const ir::TransitionSystem& ts,
             const std::vector<const ir::Property*>& targets, bool checkingCovers,
             const SmtExportOptions& options) {
    const std::string logic = detectLogic(ts, options);
    SymbolAllocator syms;

    // Reserve VMT annotation wrapper names.
    syms.reserve(".init");
    syms.reserve(".trans");

    WireOrder wireOrder = computeWireOrder(ts);
    std::unordered_set<ir::SignalId> acyclicWires(wireOrder.acyclic.begin(),
                                                  wireOrder.acyclic.end());

    std::vector<std::string> curSyms(ts.signals.size());
    std::vector<std::string> nextSyms(ts.signals.size());
    std::vector<ir::SignalId> stateIds;

    for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
        const auto& sig = ts.signals[id];
        curSyms[id] = syms.alloc(sig.name);
        if (sig.kind == ir::SignalKind::State) {
            nextSyms[id] = syms.alloc(sig.name + ".next");
            stateIds.push_back(id);
        }
    }

    SmtExprEmitter em(
        ts, syms, [&](ir::SignalId id) { return curSyms[id]; },
        /*useLetBindings=*/false, "");

    for (const auto& sig : ts.signals) {
        em.registerRoot(sig.def);
        em.registerRoot(sig.init);
        em.registerRoot(sig.next);
    }
    if (options.includeAssumes) {
        for (const auto* a : ts.assumes()) {
            em.registerRoot(a->enable);
            em.registerRoot(a->cond);
        }
    }
    for (const auto* p : targets) {
        em.registerRoot(p->enable);
        em.registerRoot(p->antecedent);
        em.registerRoot(p->cond);
    }

    // Emit acyclic wire definitions in exact topological order interleaved with hoisted helpers.
    for (ir::SignalId wid : wireOrder.acyclic) {
        const auto& sig = ts.signals[wid];
        std::string body = em.emit(sig.def);
        em.addNamedDef(curSyms[wid], formatSort(sig.sort), std::move(body));
    }

    std::vector<std::string> cyclicWireEqs;
    for (ir::SignalId wid : wireOrder.cyclic)
        cyclicWireEqs.push_back("(= " + curSyms[wid] + " " + em.emit(ts.signals[wid].def) + ")");

    std::vector<std::string> initTerms;
    bool initUsesNonState = false;
    std::function<bool(const ir::ExprPtr&)> exprTouchesNonState = [&](const ir::ExprPtr& e) -> bool {
        if (!e)
            return false;
        if (e->op == ir::Op::Var) {
            ir::SignalId id = e->var();
            if (id < ts.signals.size()) {
                if (ts.signals[id].kind == ir::SignalKind::Input)
                    return true;
                if (ts.signals[id].kind == ir::SignalKind::Wire && ts.signals[id].def)
                    return exprTouchesNonState(ts.signals[id].def);
            }
            return false;
        }
        if (e->op == ir::Op::RealToIntRound || e->op == ir::Op::RealToIntTrunc ||
            e->op == ir::Op::Div || e->op == ir::Op::Mod) {
            return true;
        }
        for (const auto& a : e->args) {
            if (exprTouchesNonState(a))
                return true;
        }
        return false;
    };

    for (ir::SignalId sid : stateIds) {
        if (ts.signals[sid].init) {
            if (exprTouchesNonState(ts.signals[sid].init))
                initUsesNonState = true;
            initTerms.push_back("(= " + curSyms[sid] + " " + em.emit(ts.signals[sid].init) + ")");
        }
    }

    std::vector<std::string> assumeTerms;
    if (options.includeAssumes) {
        for (const auto* a : ts.assumes()) {
            std::string h = em.emitPropertyHolds(*a);
            if (h != "true")
                assumeTerms.push_back(std::move(h));
        }
    }

    std::vector<std::string> nextTerms;
    for (ir::SignalId sid : stateIds) {
        const auto& sig = ts.signals[sid];
        if (sig.next)
            nextTerms.push_back("(= " + nextSyms[sid] + " " + em.emit(sig.next) + ")");
        else
            nextTerms.push_back("(= " + nextSyms[sid] + " " + curSyms[sid] + ")");
    }

    // Emit properties (before finalizing auxConstraints so all property aux vars are captured!).
    struct VmtProp {
        std::string name;
        std::string body;
        bool isCover = false;
    };
    std::vector<VmtProp> vmtProps;
    vmtProps.reserve(targets.size());
    for (const auto* p : targets) {
        std::string body = checkingCovers ? ("(not " + em.emitCoverHit(*p) + ")")
                                          : em.emitPropertyHolds(*p);
        vmtProps.push_back({p->name, std::move(body), checkingCovers});
    }

    // Collect shared step side-constraints (cyclic wires + aux constraints + assumes).
    std::vector<std::string> sidePremises;
    for (const auto& c : cyclicWireEqs)
        sidePremises.push_back(c);
    for (const auto& ac : em.auxConstraints())
        sidePremises.push_back(ac);
    for (const auto& a : assumeTerms)
        sidePremises.push_back(a);
    std::string sideCond = joinAnd(sidePremises);

    // If State::init references inputs/aux or cyclic wires, include side constraints in `:init`.
    if (initUsesNonState || !cyclicWireEqs.empty()) {
        for (const auto& s : sidePremises)
            initTerms.push_back(s);
    }

    std::vector<std::string> transTerms = sidePremises;
    for (const auto& nt : nextTerms)
        transTerms.push_back(nt);

    // --- Write VMT file in strict declaration-before-use order ---
    os << "; Generated by FormalRNM (VMT symbolic transition system for nuXmv / ic3ia)\n";
    if (!ts.top.empty())
        os << "; Top module: " << ts.top << '\n';
    os << "; States: " << stateIds.size() << ", Signals: " << ts.signals.size()
       << ", Properties: " << vmtProps.size() << '\n';
    os << "(set-logic " << logic << ")\n\n";

    os << "; --- State variables ---\n";
    for (ir::SignalId sid : stateIds) {
        std::string srt = formatSort(ts.signals[sid].sort);
        os << "(declare-fun " << curSyms[sid] << " () " << srt << ")\n";
        os << "(declare-fun " << nextSyms[sid] << " () " << srt << ")\n";
    }
    for (size_t i = 0; i < stateIds.size(); ++i) {
        ir::SignalId sid = stateIds[i];
        std::string svDef = syms.alloc(".sv_" + std::to_string(i));
        os << "(define-fun " << svDef << " () " << formatSort(ts.signals[sid].sort) << " (! "
           << curSyms[sid] << " :next " << nextSyms[sid] << "))\n";
    }

    os << "\n; --- Inputs & auxiliary variables ---\n";
    for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
        const auto& sig = ts.signals[id];
        if (sig.kind == ir::SignalKind::Input ||
            (sig.kind == ir::SignalKind::Wire && !acyclicWires.contains(id))) {
            os << "(declare-fun " << curSyms[id] << " () " << formatSort(sig.sort) << ")\n";
        }
    }
    for (const auto& d : em.auxDecls())
        os << "(declare-fun " << d.name << " () " << d.sort << ")\n";

    if (!em.helperDefs().empty()) {
        os << "\n; --- Shared subexpressions & combinational wires ---\n";
        for (const auto& h : em.helperDefs())
            os << "(define-fun " << h.name << " () " << h.sort << " " << h.body << ")\n";
    }

    os << "\n; --- Initial state & transition relation ---\n";
    os << "(define-fun .init () Bool (! " << joinAnd(initTerms) << " :init true))\n";
    os << "(define-fun .trans () Bool (! " << joinAnd(transTerms) << " :trans true))\n";

    if (!vmtProps.empty()) {
        os << "\n; --- Invariant properties ---\n";
        for (size_t i = 0; i < vmtProps.size(); ++i) {
            if (vmtProps[i].isCover)
                os << "; Cover property '" << vmtProps[i].name
                   << "' (reachable iff invariant fails)\n";
            else
                os << "; Assert property '" << vmtProps[i].name << "'\n";
            std::string pDef = syms.alloc(".prop_" + std::to_string(i));
            std::string guarded =
                (sideCond == "true") ? vmtProps[i].body
                                     : ("(=> " + sideCond + " " + vmtProps[i].body + ")");
            os << "(define-fun " << pDef << " () Bool (! " << guarded << " :invar-property " << i
               << "))\n";
        }
    }
}

// ---------------------------------------------------------------------------
// Format 3: CHC-SMT2 (Constrained Horn Clauses for Z3 Spacer / Golem / Eldarica)
// ---------------------------------------------------------------------------
void emitChc(std::ostream& os, const ir::TransitionSystem& ts,
             const std::vector<const ir::Property*>& targets, bool checkingCovers,
             const SmtExportOptions& options) {
    const std::string logic = detectLogic(ts, options);
    SymbolAllocator syms;

    WireOrder wireOrder = computeWireOrder(ts);
    std::unordered_set<ir::SignalId> acyclicWires(wireOrder.acyclic.begin(),
                                                  wireOrder.acyclic.end());

    std::vector<ir::SignalId> stateIds;
    std::vector<std::string> curSyms(ts.signals.size());
    std::vector<std::string> nextSyms(ts.signals.size());

    std::string invName = syms.alloc("Inv");
    for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
        const auto& sig = ts.signals[id];
        if (acyclicWires.contains(id))
            continue;
        curSyms[id] = syms.alloc(sig.name);
        if (sig.kind == ir::SignalKind::State) {
            nextSyms[id] = syms.alloc(sig.name + ".next");
            stateIds.push_back(id);
        }
    }

    auto invApp = [&](const std::vector<std::string>& argMap) -> std::string {
        if (stateIds.empty())
            return invName;
        std::string out = "(" + invName;
        for (ir::SignalId sid : stateIds) {
            out.push_back(' ');
            out += argMap[sid];
        }
        out.push_back(')');
        return out;
    };

    auto emitClause = [&](const std::vector<SmtExprEmitter::VarDecl>& qvars,
                          const std::string& body) {
        if (qvars.empty()) {
            os << "(assert " << body << ")\n";
            return;
        }
        os << "(assert (forall (";
        for (size_t i = 0; i < qvars.size(); ++i) {
            if (i > 0)
                os << ' ';
            os << '(' << qvars[i].name << ' ' << qvars[i].sort << ')';
        }
        os << ")\n  " << body << "))\n";
    };

    auto inlineWireFn = [&](ir::SignalId id) -> ir::ExprPtr {
        if (acyclicWires.contains(id))
            return ts.signals[id].def;
        return nullptr;
    };

    os << "; Generated by FormalRNM (CHC-SMT2 Horn clauses for Z3 Spacer / Golem / Eldarica)\n";
    if (!ts.top.empty())
        os << "; Top module: " << ts.top << '\n';
    os << "; States: " << stateIds.size() << ", Properties: " << targets.size() << '\n';
    if (!targets.empty()) {
        os << "; Query semantics: "
           << (checkingCovers
                   ? "UNSAT = cover reachable (witness exists); SAT = unreachable for all cycles\n"
                   : "SAT = SAFE (inductive invariant exists); UNSAT = UNSAFE (counterexample exists)\n");
    }
    os << "(set-logic " << logic << ")\n\n";

    os << "(declare-fun " << invName << " (";
    for (size_t i = 0; i < stateIds.size(); ++i) {
        if (i > 0)
            os << ' ';
        os << formatSort(ts.signals[stateIds[i]].sort);
    }
    os << ") Bool)\n\n";

    // --- Clause 1: Initiation ---
    {
        SymbolAllocator cSyms = syms;
        SmtExprEmitter em(
            ts, cSyms, [&](ir::SignalId id) { return curSyms[id]; },
            /*useLetBindings=*/true, "_i");
        em.setInlineWireLookup(inlineWireFn);

        for (ir::SignalId wid : wireOrder.acyclic)
            em.registerRoot(ts.signals[wid].def);
        for (ir::SignalId sid : stateIds)
            em.registerRoot(ts.signals[sid].init);
        for (ir::SignalId wid : wireOrder.cyclic)
            em.registerRoot(ts.signals[wid].def);
        if (options.includeAssumes) {
            for (const auto* a : ts.assumes()) {
                em.registerRoot(a->enable);
                em.registerRoot(a->cond);
            }
        }

        std::vector<std::string> premises;
        for (ir::SignalId sid : stateIds) {
            if (ts.signals[sid].init)
                premises.push_back("(= " + curSyms[sid] + " " + em.emit(ts.signals[sid].init) +
                                   ")");
        }
        for (ir::SignalId wid : wireOrder.cyclic)
            premises.push_back("(= " + curSyms[wid] + " " + em.emit(ts.signals[wid].def) + ")");
        if (options.includeAssumes) {
            for (const auto* a : ts.assumes()) {
                std::string h = em.emitPropertyHolds(*a);
                if (h != "true")
                    premises.push_back(std::move(h));
            }
        }
        for (const auto& ac : em.auxConstraints())
            premises.push_back(ac);

        std::string head = invApp(curSyms);
        std::string body =
            premises.empty() ? head : ("(=> " + joinAnd(premises) + " " + head + ")");
        body = em.wrapWithLets(std::move(body));

        std::vector<SmtExprEmitter::VarDecl> qvars;
        std::unordered_set<ir::SignalId> qSigs(stateIds.begin(), stateIds.end());
        for (ir::SignalId id : em.usedSignals())
            qSigs.insert(id);
        for (ir::SignalId wid : wireOrder.cyclic)
            qSigs.insert(wid);
        for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
            if (qSigs.contains(id))
                qvars.push_back({curSyms[id], formatSort(ts.signals[id].sort)});
        }
        for (const auto& d : em.auxDecls())
            qvars.push_back(d);

        os << "; --- Initiation ---\n";
        emitClause(qvars, body);
        os << '\n';
    }

    // --- Clause 2: Consecution (Transition) ---
    if (!stateIds.empty()) {
        SymbolAllocator cSyms = syms;
        SmtExprEmitter em(
            ts, cSyms, [&](ir::SignalId id) { return curSyms[id]; },
            /*useLetBindings=*/true, "_t");
        em.setInlineWireLookup(inlineWireFn);

        for (ir::SignalId wid : wireOrder.acyclic)
            em.registerRoot(ts.signals[wid].def);
        for (ir::SignalId sid : stateIds)
            em.registerRoot(ts.signals[sid].next);
        for (ir::SignalId wid : wireOrder.cyclic)
            em.registerRoot(ts.signals[wid].def);
        if (options.includeAssumes) {
            for (const auto* a : ts.assumes()) {
                em.registerRoot(a->enable);
                em.registerRoot(a->cond);
            }
        }

        std::vector<std::string> premises;
        premises.push_back(invApp(curSyms));
        for (ir::SignalId wid : wireOrder.cyclic)
            premises.push_back("(= " + curSyms[wid] + " " + em.emit(ts.signals[wid].def) + ")");
        if (options.includeAssumes) {
            for (const auto* a : ts.assumes()) {
                std::string h = em.emitPropertyHolds(*a);
                if (h != "true")
                    premises.push_back(std::move(h));
            }
        }
        for (ir::SignalId sid : stateIds) {
            if (ts.signals[sid].next)
                premises.push_back("(= " + nextSyms[sid] + " " + em.emit(ts.signals[sid].next) +
                                   ")");
            else
                premises.push_back("(= " + nextSyms[sid] + " " + curSyms[sid] + ")");
        }
        for (const auto& ac : em.auxConstraints())
            premises.push_back(ac);

        std::string body = "(=> " + joinAnd(premises) + " " + invApp(nextSyms) + ")";
        body = em.wrapWithLets(std::move(body));

        std::vector<SmtExprEmitter::VarDecl> qvars;
        std::unordered_set<ir::SignalId> qSigs(stateIds.begin(), stateIds.end());
        for (ir::SignalId id : em.usedSignals())
            qSigs.insert(id);
        for (ir::SignalId wid : wireOrder.cyclic)
            qSigs.insert(wid);
        for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
            if (qSigs.contains(id))
                qvars.push_back({curSyms[id], formatSort(ts.signals[id].sort)});
        }
        for (ir::SignalId sid : stateIds)
            qvars.push_back({nextSyms[sid], formatSort(ts.signals[sid].sort)});
        for (const auto& d : em.auxDecls())
            qvars.push_back(d);

        os << "; --- Transition (consecution) ---\n";
        emitClause(qvars, body);
        os << '\n';
    }

    // --- Clause 3: Safety / Query ---
    if (!targets.empty()) {
        SymbolAllocator cSyms = syms;
        SmtExprEmitter em(
            ts, cSyms, [&](ir::SignalId id) { return curSyms[id]; },
            /*useLetBindings=*/true, "_q");
        em.setInlineWireLookup(inlineWireFn);

        for (ir::SignalId wid : wireOrder.acyclic)
            em.registerRoot(ts.signals[wid].def);
        for (ir::SignalId wid : wireOrder.cyclic)
            em.registerRoot(ts.signals[wid].def);
        if (options.includeAssumes) {
            for (const auto* a : ts.assumes()) {
                em.registerRoot(a->enable);
                em.registerRoot(a->cond);
            }
        }
        for (const auto* p : targets) {
            em.registerRoot(p->enable);
            em.registerRoot(p->antecedent);
            em.registerRoot(p->cond);
        }

        std::vector<std::string> premises;
        premises.push_back(invApp(curSyms));
        for (ir::SignalId wid : wireOrder.cyclic)
            premises.push_back("(= " + curSyms[wid] + " " + em.emit(ts.signals[wid].def) + ")");
        if (options.includeAssumes) {
            for (const auto* a : ts.assumes()) {
                std::string h = em.emitPropertyHolds(*a);
                if (h != "true")
                    premises.push_back(std::move(h));
            }
        }

        std::vector<std::string> badDisjuncts;
        for (const auto* p : targets) {
            badDisjuncts.push_back(checkingCovers ? em.emitCoverHit(*p)
                                                  : em.emitPropertyViolation(*p));
        }
        premises.push_back(joinOr(badDisjuncts));
        for (const auto& ac : em.auxConstraints())
            premises.push_back(ac);

        std::string body = "(=> " + joinAnd(premises) + " false)";
        body = em.wrapWithLets(std::move(body));

        std::vector<SmtExprEmitter::VarDecl> qvars;
        std::unordered_set<ir::SignalId> qSigs(stateIds.begin(), stateIds.end());
        for (ir::SignalId id : em.usedSignals())
            qSigs.insert(id);
        for (ir::SignalId wid : wireOrder.cyclic)
            qSigs.insert(wid);
        for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
            if (qSigs.contains(id))
                qvars.push_back({curSyms[id], formatSort(ts.signals[id].sort)});
        }
        for (const auto& d : em.auxDecls())
            qvars.push_back(d);

        os << "; --- Safety query (" << (checkingCovers ? "cover hit" : "assertion violation")
           << ") ---\n";
        emitClause(qvars, body);
        os << '\n';
    }

    if (options.includeCheckSat) {
        os << "(check-sat)\n";
        os << "(exit)\n";
    }
}

} // namespace

SmtExporter::SmtExporter(const ir::TransitionSystem& ts) : ts_(ts) {}

std::string SmtExporter::exportString(const SmtExportOptions& options) const {
    std::ostringstream os;
    write(os, options);
    return os.str();
}

void SmtExporter::write(std::ostream& os, const SmtExportOptions& options) const {
    SelectedTargets sel = selectExportTargets(ts_, options);
    switch (options.format) {
        case SmtFormat::Smt2:
            emitSmt2Bmc(os, *sel.ts, sel.targets, sel.checkingCovers, options);
            return;
        case SmtFormat::Vmt:
            emitVmt(os, *sel.ts, sel.targets, sel.checkingCovers, options);
            return;
        case SmtFormat::Chc:
            emitChc(os, *sel.ts, sel.targets, sel.checkingCovers, options);
            return;
    }
    throw std::runtime_error("unsupported SMT export format");
}

void SmtExporter::writeFile(const std::string& path, const SmtExportOptions& options) const {
    std::ofstream os(path);
    if (!os)
        throw std::runtime_error("unable to open SMT export file for writing: " + path);
    write(os, options);
    os.flush();
    if (!os)
        throw std::runtime_error("error writing SMT export file: " + path);
}

std::string exportSmt(const ir::TransitionSystem& ts, const SmtExportOptions& options) {
    return SmtExporter(ts).exportString(options);
}

void writeSmtFile(const std::string& path, const ir::TransitionSystem& ts,
                  const SmtExportOptions& options) {
    SmtExporter(ts).writeFile(path, options);
}

} // namespace formalrnm
