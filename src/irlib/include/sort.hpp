// SPDX-License-Identifier: MIT
//
// Value sorts for FormalRNM's mixed-domain IR (BitVec and Real).
#pragma once

#include <cstdint>
#include <string>

namespace formalrnm::ir {

struct Sort {
    enum class Kind : uint8_t { BitVec, Real };

    Kind kind = Kind::BitVec;
    uint32_t width = 1; ///< Bit-vector width (unused for Real).
    bool isSigned = false;

    static Sort bv(uint32_t w, bool s = false) { return {Kind::BitVec, w, s}; }
    static Sort boolean() { return bv(1); }
    static Sort real() { return {Kind::Real, 0, true}; }

    bool isReal() const { return kind == Kind::Real; }
    bool isBV() const { return kind == Kind::BitVec; }

    bool operator==(const Sort& o) const {
        return kind == o.kind && (isReal() || (width == o.width && isSigned == o.isSigned));
    }

    std::string str() const {
        if (isReal())
            return "real";
        return std::string(isSigned ? "sbv" : "bv") + std::to_string(width);
    }
};

} // namespace formalrnm::ir
