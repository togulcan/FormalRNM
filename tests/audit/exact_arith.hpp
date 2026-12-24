// SPDX-License-Identifier: MIT
//
// Exact integers and rationals of any size, independent of Z3.
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace formalrnm::audit {

// ============================================================================
// Arbitrary-precision integer (base 2^32 limbs, sign-magnitude) — Z3-free
// ============================================================================
class BigInt {
public:
    BigInt() = default;

    static BigInt fromUint64(uint64_t v) {
        BigInt r;
        if (v == 0)
            return r;
        r.limbs_.push_back(static_cast<uint32_t>(v & 0xFFFFFFFFu));
        if (v >> 32)
            r.limbs_.push_back(static_cast<uint32_t>(v >> 32));
        return r;
    }

    static BigInt fromInt64(int64_t v) {
        if (v >= 0)
            return fromUint64(static_cast<uint64_t>(v));
        uint64_t mag = static_cast<uint64_t>(-(v + 1)) + 1u;
        BigInt r = fromUint64(mag);
        r.neg_ = true;
        return r;
    }

    static BigInt fromDecimal(std::string_view s) {
        size_t i = 0;
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i])))
            ++i;
        bool neg = false;
        if (i < s.size() && (s[i] == '-' || s[i] == '+')) {
            neg = (s[i] == '-');
            ++i;
        }
        BigInt r;
        BigInt ten = fromUint64(10);
        for (; i < s.size(); ++i) {
            if (std::isspace(static_cast<unsigned char>(s[i])))
                continue;
            if (s[i] < '0' || s[i] > '9')
                throw std::runtime_error("invalid decimal integer: " + std::string(s));
            r = r * ten + fromUint64(static_cast<uint64_t>(s[i] - '0'));
        }
        if (neg && !r.isZero())
            r.neg_ = true;
        return r;
    }

    /// Converts LSB-first bit vector to BigInt (signed two's complement or unsigned).
    static BigInt fromBits(const std::vector<bool>& bitsLsbFirst, bool isSigned) {
        if (bitsLsbFirst.empty())
            return {};
        const size_t w = bitsLsbFirst.size();
        const bool isNeg = isSigned && bitsLsbFirst[w - 1];
        if (!isNeg) {
            BigInt r;
            r.limbs_.assign((w + 31) / 32, 0u);
            for (size_t i = 0; i < w; ++i) {
                if (bitsLsbFirst[i])
                    r.limbs_[i / 32] |= (uint32_t{1} << (i % 32));
            }
            r.trim();
            return r;
        }
        // Two's complement magnitude: (~bits + 1) mod 2^w.
        std::vector<bool> mag(w, false);
        bool carry = true;
        for (size_t i = 0; i < w; ++i) {
            bool inv = !bitsLsbFirst[i];
            mag[i] = inv ^ carry;
            carry = inv && carry;
        }
        BigInt r;
        r.limbs_.assign((w + 31) / 32, 0u);
        for (size_t i = 0; i < w; ++i) {
            if (mag[i])
                r.limbs_[i / 32] |= (uint32_t{1} << (i % 32));
        }
        if (carry) {
            // Exactly -2^(w-1) (e.g. 0x8000...): mag wrapped to 0, carry = 1 at bit w?
            // Actually for 1000..0: inv = 0111..1, +1 = 1000..0, carry = 0.
            // Carry is only true for all-zeros, which has isNeg == false.
        }
        r.trim();
        if (!r.isZero())
            r.neg_ = true;
        return r;
    }

    /// Converts signed/unsigned BigInt to two's-complement LSB-first bit vector of width `w`.
    std::vector<bool> toBits(uint32_t w) const {
        std::vector<bool> out(w, false);
        if (!neg_) {
            for (uint32_t i = 0; i < w; ++i)
                out[i] = getBit(i);
            return out;
        }
        // Two's complement of -|this|: (~|this| + 1) mod 2^w.
        bool carry = true;
        for (uint32_t i = 0; i < w; ++i) {
            bool inv = !getBit(i);
            out[i] = inv ^ carry;
            carry = inv && carry;
        }
        return out;
    }

    bool isZero() const { return limbs_.empty(); }
    bool isNeg() const { return neg_; }

    BigInt abs() const {
        BigInt r = *this;
        r.neg_ = false;
        return r;
    }

    BigInt operator-() const {
        BigInt r = *this;
        if (!r.isZero())
            r.neg_ = !r.neg_;
        return r;
    }

    size_t bitLength() const {
        if (limbs_.empty())
            return 0;
        uint32_t top = limbs_.back();
        size_t bits = (limbs_.size() - 1) * 32;
        while (top > 0) {
            ++bits;
            top >>= 1;
        }
        return bits;
    }

    bool getBit(size_t idx) const {
        size_t limb = idx / 32;
        if (limb >= limbs_.size())
            return false;
        return ((limbs_[limb] >> (idx % 32)) & 1u) != 0;
    }

    void setBit(size_t idx) {
        size_t limb = idx / 32;
        if (limb >= limbs_.size())
            limbs_.resize(limb + 1, 0u);
        limbs_[limb] |= (uint32_t{1} << (idx % 32));
    }

    static int cmpAbs(const BigInt& a, const BigInt& b) {
        if (a.limbs_.size() != b.limbs_.size())
            return a.limbs_.size() < b.limbs_.size() ? -1 : 1;
        for (size_t i = a.limbs_.size(); i-- > 0;) {
            if (a.limbs_[i] != b.limbs_[i])
                return a.limbs_[i] < b.limbs_[i] ? -1 : 1;
        }
        return 0;
    }

    static int cmp(const BigInt& a, const BigInt& b) {
        if (a.neg_ != b.neg_)
            return a.neg_ ? -1 : 1;
        int c = cmpAbs(a, b);
        return a.neg_ ? -c : c;
    }

    bool operator==(const BigInt& o) const { return neg_ == o.neg_ && limbs_ == o.limbs_; }
    bool operator!=(const BigInt& o) const { return !(*this == o); }
    bool operator<(const BigInt& o) const { return cmp(*this, o) < 0; }
    bool operator<=(const BigInt& o) const { return cmp(*this, o) <= 0; }
    bool operator>(const BigInt& o) const { return cmp(*this, o) > 0; }
    bool operator>=(const BigInt& o) const { return cmp(*this, o) >= 0; }

    static BigInt addAbs(const BigInt& a, const BigInt& b) {
        BigInt r;
        size_t n = std::max(a.limbs_.size(), b.limbs_.size());
        r.limbs_.resize(n, 0u);
        uint64_t carry = 0;
        for (size_t i = 0; i < n; ++i) {
            uint64_t av = i < a.limbs_.size() ? a.limbs_[i] : 0u;
            uint64_t bv = i < b.limbs_.size() ? b.limbs_[i] : 0u;
            uint64_t sum = av + bv + carry;
            r.limbs_[i] = static_cast<uint32_t>(sum & 0xFFFFFFFFu);
            carry = sum >> 32;
        }
        if (carry)
            r.limbs_.push_back(static_cast<uint32_t>(carry));
        r.trim();
        return r;
    }

    // Precondition: |a| >= |b|.
    static BigInt subAbs(const BigInt& a, const BigInt& b) {
        BigInt r;
        r.limbs_.resize(a.limbs_.size(), 0u);
        int64_t borrow = 0;
        for (size_t i = 0; i < a.limbs_.size(); ++i) {
            int64_t av = static_cast<int64_t>(a.limbs_[i]);
            int64_t bv = i < b.limbs_.size() ? static_cast<int64_t>(b.limbs_[i]) : 0;
            int64_t diff = av - bv - borrow;
            if (diff < 0) {
                diff += (int64_t{1} << 32);
                borrow = 1;
            } else {
                borrow = 0;
            }
            r.limbs_[i] = static_cast<uint32_t>(diff);
        }
        r.trim();
        return r;
    }

    BigInt operator+(const BigInt& o) const {
        if (neg_ == o.neg_) {
            BigInt r = addAbs(*this, o);
            r.neg_ = !r.isZero() && neg_;
            return r;
        }
        int c = cmpAbs(*this, o);
        if (c == 0)
            return {};
        if (c > 0) {
            BigInt r = subAbs(*this, o);
            r.neg_ = !r.isZero() && neg_;
            return r;
        }
        BigInt r = subAbs(o, *this);
        r.neg_ = !r.isZero() && o.neg_;
        return r;
    }

    BigInt operator-(const BigInt& o) const { return *this + (-o); }

    BigInt operator*(const BigInt& o) const {
        if (isZero() || o.isZero())
            return {};
        BigInt r;
        r.limbs_.assign(limbs_.size() + o.limbs_.size(), 0u);
        for (size_t i = 0; i < limbs_.size(); ++i) {
            uint64_t carry = 0;
            for (size_t j = 0; j < o.limbs_.size(); ++j) {
                uint64_t prod = uint64_t(limbs_[i]) * uint64_t(o.limbs_[j]) + r.limbs_[i + j] + carry;
                r.limbs_[i + j] = static_cast<uint32_t>(prod & 0xFFFFFFFFu);
                carry = prod >> 32;
            }
            if (carry)
                r.limbs_[i + o.limbs_.size()] += static_cast<uint32_t>(carry);
        }
        r.trim();
        r.neg_ = !r.isZero() && (neg_ != o.neg_);
        return r;
    }

    void shl1() {
        uint32_t carry = 0;
        for (uint32_t& l : limbs_) {
            uint32_t nextCarry = l >> 31;
            l = (l << 1) | carry;
            carry = nextCarry;
        }
        if (carry)
            limbs_.push_back(carry);
    }

    /// Returns {quotient, remainder} for |a| / |b| (b != 0).
    static std::pair<BigInt, BigInt> divModAbs(const BigInt& a, const BigInt& b) {
        if (b.isZero())
            throw std::runtime_error("BigInt division by zero");
        BigInt absA = a.abs();
        BigInt absB = b.abs();
        if (cmpAbs(absA, absB) < 0)
            return {{}, absA};
        BigInt q;
        BigInt r;
        size_t nBits = absA.bitLength();
        for (size_t i = nBits; i-- > 0;) {
            r.shl1();
            if (absA.getBit(i)) {
                if (r.limbs_.empty())
                    r.limbs_.push_back(1u);
                else
                    r.limbs_[0] |= 1u;
            }
            if (cmpAbs(r, absB) >= 0) {
                r = subAbs(r, absB);
                q.setBit(i);
            }
        }
        q.trim();
        r.trim();
        return {q, r};
    }

    static BigInt gcd(BigInt a, BigInt b) {
        a = a.abs();
        b = b.abs();
        while (!b.isZero()) {
            auto [_, rem] = divModAbs(a, b);
            a = std::move(b);
            b = std::move(rem);
        }
        return a;
    }

    std::string toDecimal() const {
        if (isZero())
            return "0";
        BigInt cur = abs();
        BigInt ten = fromUint64(10);
        std::string digits;
        while (!cur.isZero()) {
            auto [q, r] = divModAbs(cur, ten);
            uint32_t d = r.limbs_.empty() ? 0u : r.limbs_[0];
            digits.push_back(static_cast<char>('0' + d));
            cur = std::move(q);
        }
        if (neg_)
            digits.push_back('-');
        std::reverse(digits.begin(), digits.end());
        return digits;
    }

private:
    void trim() {
        while (!limbs_.empty() && limbs_.back() == 0u)
            limbs_.pop_back();
        if (limbs_.empty())
            neg_ = false;
    }

    std::vector<uint32_t> limbs_;
    bool neg_ = false;
};

// ============================================================================
// Arbitrary-precision exact rational (num / den, den > 0, reduced) — Z3-free
// ============================================================================
class BigRat {
public:
    BigRat() : num_(BigInt::fromUint64(0)), den_(BigInt::fromUint64(1)) {}
    BigRat(BigInt n, BigInt d) : num_(std::move(n)), den_(std::move(d)) { normalize(); }
    explicit BigRat(BigInt n) : num_(std::move(n)), den_(BigInt::fromUint64(1)) {}

    /// Parses decimal ("2.52", "-0.02"), rational ("121/50", "(- 3/2)"), or integer ("0").
    static BigRat parse(std::string_view raw) {
        std::string s;
        s.reserve(raw.size());
        for (char c : raw) {
            if (!std::isspace(static_cast<unsigned char>(c)) && c != '(' && c != ')')
                s.push_back(c);
        }
        if (s.empty())
            throw std::runtime_error("empty rational text");

        auto slash = s.find('/');
        if (slash != std::string::npos) {
            BigRat lhs = parseDecimal(s.substr(0, slash));
            BigRat rhs = parseDecimal(s.substr(slash + 1));
            return lhs / rhs;
        }
        return parseDecimal(s);
    }

    bool isZero() const { return num_.isZero(); }
    const BigInt& num() const { return num_; }
    const BigInt& den() const { return den_; }

    BigRat operator-() const { return BigRat(-num_, den_); }
    BigRat operator+(const BigRat& o) const {
        return BigRat(num_ * o.den_ + o.num_ * den_, den_ * o.den_);
    }
    BigRat operator-(const BigRat& o) const {
        return BigRat(num_ * o.den_ - o.num_ * den_, den_ * o.den_);
    }
    BigRat operator*(const BigRat& o) const { return BigRat(num_ * o.num_, den_ * o.den_); }
    BigRat operator/(const BigRat& o) const {
        if (o.isZero())
            throw std::runtime_error("BigRat division by zero");
        return BigRat(num_ * o.den_, den_ * o.num_);
    }

    bool operator==(const BigRat& o) const { return num_ == o.num_ && den_ == o.den_; }
    bool operator!=(const BigRat& o) const { return !(*this == o); }
    bool operator<(const BigRat& o) const { return num_ * o.den_ < o.num_ * den_; }
    bool operator<=(const BigRat& o) const { return num_ * o.den_ <= o.num_ * den_; }
    bool operator>(const BigRat& o) const { return num_ * o.den_ > o.num_ * den_; }
    bool operator>=(const BigRat& o) const { return num_ * o.den_ >= o.num_ * den_; }

    /// IEEE 1800 `$rtoi`: truncate toward zero.
    BigInt truncToInt() const {
        auto [q, _] = BigInt::divModAbs(num_, den_);
        return num_.isNeg() ? -q : q;
    }

    /// IEEE 1800 implicit real->int: round half away from zero.
    BigInt roundHalfAwayFromZero() const {
        auto [q, rem] = BigInt::divModAbs(num_, den_);
        if (rem + rem >= den_)
            q = q + BigInt::fromUint64(1);
        return num_.isNeg() ? -q : q;
    }

    std::string str() const {
        if (den_ == BigInt::fromUint64(1))
            return num_.toDecimal();
        return num_.toDecimal() + "/" + den_.toDecimal();
    }

private:
    static BigRat parseDecimal(std::string_view s) {
        if (s.empty())
            throw std::runtime_error("empty decimal");
        bool neg = false;
        size_t pos = 0;
        if (s[pos] == '-' || s[pos] == '+') {
            neg = (s[pos] == '-');
            ++pos;
        }
        std::string_view body = s.substr(pos);
        auto dot = body.find('.');
        if (dot == std::string::npos) {
            BigInt v = BigInt::fromDecimal(body);
            return BigRat(neg ? -v : v);
        }
        std::string digits(body.substr(0, dot));
        std::string frac(body.substr(dot + 1));
        digits += frac;
        BigInt num = BigInt::fromDecimal(digits);
        BigInt den = BigInt::fromUint64(1);
        BigInt ten = BigInt::fromUint64(10);
        for (size_t i = 0; i < frac.size(); ++i)
            den = den * ten;
        return BigRat(neg ? -num : num, std::move(den));
    }

    void normalize() {
        if (den_.isZero())
            throw std::runtime_error("zero denominator in BigRat");
        if (den_.isNeg()) {
            num_ = -num_;
            den_ = -den_;
        }
        if (num_.isZero()) {
            den_ = BigInt::fromUint64(1);
            return;
        }
        BigInt g = BigInt::gcd(num_, den_);
        if (g > BigInt::fromUint64(1)) {
            num_ = (num_.isNeg() ? -BigInt::divModAbs(num_, g).first
                                 : BigInt::divModAbs(num_, g).first);
            den_ = BigInt::divModAbs(den_, g).first;
        }
    }

    BigInt num_;
    BigInt den_;
};

} // namespace formalrnm::audit
