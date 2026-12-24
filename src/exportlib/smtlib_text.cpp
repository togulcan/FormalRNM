// SPDX-License-Identifier: MIT
#include "smtlib_text.hpp"

#include <cctype>
#include <stdexcept>

namespace formalrnm::smt {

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

/// Joins `terms` with `op`. `neutral` terms are dropped, and one `absorbing` term decides it all.
std::string joinTerms(const std::vector<std::string>& terms, std::string_view op,
                      std::string_view neutral, std::string_view absorbing) {
    std::vector<const std::string*> kept;
    for (const auto& t : terms) {
        if (t == absorbing)
            return t;
        if (t != neutral)
            kept.push_back(&t);
    }
    if (kept.empty())
        return std::string(neutral);
    if (kept.size() == 1)
        return *kept[0];
    std::string out = "(" + std::string(op);
    for (const auto* t : kept)
        out += " " + *t;
    return out + ")";
}

} // namespace

std::string quoteSymbol(std::string_view raw) {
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
    return formatBvLiteral(std::vector<bool>(width, false), width);
}

std::string formatBvAllOnes(uint32_t width) {
    return formatBvLiteral(std::vector<bool>(width, true), width);
}

std::string joinAnd(const std::vector<std::string>& terms) {
    return joinTerms(terms, "and", "true", "false");
}

std::string joinOr(const std::vector<std::string>& terms) {
    return joinTerms(terms, "or", "false", "true");
}

std::string SymbolAllocator::alloc(std::string_view preferredRaw) {
    std::string cand = quoteSymbol(preferredRaw);
    if (used_.insert(cand).second)
        return cand;
    for (uint64_t suffix = 1;; ++suffix) {
        std::string alt = quoteSymbol(std::string(preferredRaw) + "_" + std::to_string(suffix));
        if (used_.insert(alt).second)
            return alt;
    }
}

} // namespace formalrnm::smt
