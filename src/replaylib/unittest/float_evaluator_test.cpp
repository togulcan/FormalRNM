// SPDX-License-Identifier: MIT
#include "float_evaluator.hpp"

#include "bit_ops.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>

using namespace formalrnm;
using namespace formalrnm::ir;
using replay::truth;
using replay::Value;

namespace {

Value evalConst(const ExprPtr& e) {
    const std::vector<Value> none;
    replay::FloatEvaluator evaluator(none);
    return evaluator.eval(e);
}

double real(const ExprPtr& e) { return std::get<double>(evalConst(e)); }

ExprPtr realOp(Op op, const char* l, const char* r) {
    return mkExpr(op, Sort::real(), {mkReal(l), mkReal(r)});
}

ExprPtr bvOp(Op op, uint64_t l, uint64_t r, uint32_t width, bool isSigned) {
    return mkExpr(op, Sort::bv(width, isSigned),
                  {mkBV(l, width, isSigned), mkBV(r, width, isSigned)});
}

/// `text` converted to `width` bits, read as a signed number.
int64_t toInt(Op op, const std::string& text, uint32_t width) {
    const auto v = evalConst(mkExpr(op, Sort::bv(width, true), {mkReal(text)}));
    return signExtend64(*bvToU64(std::get<std::vector<bool>>(v)), width);
}

bool isUnknown(const Value& v) { return std::holds_alternative<std::monostate>(v); }

} // namespace

TEST_CASE("FloatEvaluator rounds every real operation like C++", "[replay]") {
    CHECK(real(realOp(Op::Add, "0.1", "0.2")) == 0.1 + 0.2);
    CHECK(real(realOp(Op::Add, "0.1", "0.2")) != 0.3);
    CHECK(real(realOp(Op::Div, "3.0", "10.0")) == 0.3);
    CHECK(real(realOp(Op::Mul, "3.0", "1/10")) != 0.3);
    CHECK(real(mkReal("1/3")) == 1.0 / 3.0);
    CHECK(real(realOp(Op::Div, "1.0", "0.0")) == std::numeric_limits<double>::infinity());
    CHECK(std::isnan(real(realOp(Op::Div, "0.0", "0.0"))));
    CHECK(isUnknown(evalConst(mkReal("(root-obj (+ (^ x 2) (- 2)) 2)"))));
}

TEST_CASE("FloatEvaluator converts between reals and integers", "[replay]") {
    CHECK(toInt(Op::RealToIntRound, "2.5", 8) == 3);
    CHECK(toInt(Op::RealToIntRound, "-2.5", 8) == -3);
    CHECK(toInt(Op::RealToIntRound, "0.49999999999999994", 8) == 0);
    CHECK(toInt(Op::RealToIntTrunc, "-2.9", 8) == -2);
    CHECK(toInt(Op::RealToIntTrunc, "0.0", 8) == 0);
    CHECK(toInt(Op::RealToIntTrunc, "259.0", 8) == 3); // keeps the low bits
    CHECK(toInt(Op::RealToIntTrunc, "9007199254740993.0", 64) == 9007199254740992);
    CHECK(toInt(Op::RealToIntTrunc, "1e300", 8) == 0);
    CHECK(isUnknown(evalConst(mkExpr(Op::RealToIntTrunc, Sort::bv(8, true),
                                     {realOp(Op::Div, "1.0", "0.0")}))));

    auto toReal = [](const ExprPtr& e) { return real(mkExpr(Op::IntToReal, Sort::real(), {e})); };
    CHECK(toReal(mkBV(0xFF, 8, true)) == -1.0);
    CHECK(toReal(mkBV(0xFF, 8, false)) == 255.0);
    CHECK(toReal(mkBV(~uint64_t{0}, 64, false)) == 0x1p64);

    // Above 64 bits: 2^80 + 2^27 is halfway between two doubles and rounds to even, but any bit
    // below decides for the upper one.
    std::vector<bool> wide(100, false);
    wide[80] = wide[27] = true;
    CHECK(toReal(mkBV(wide, true)) == 0x1p80);
    wide[0] = true;
    CHECK(toReal(mkBV(wide, true)) == std::nextafter(0x1p80, 0x1p81));
    CHECK(toReal(mkBV(bvNeg(wide), true)) == -std::nextafter(0x1p80, 0x1p81));
}

TEST_CASE("FloatEvaluator computes bit-vectors exactly", "[replay]") {
    auto bits = [](const ExprPtr& e) {
        return *bvToU64(std::get<std::vector<bool>>(evalConst(e)));
    };
    CHECK(bits(bvOp(Op::Add, 200, 100, 8, false)) == 44);
    CHECK(bits(bvOp(Op::Div, 0xF9, 2, 8, true)) == 0xFD);  // -7 / 2 == -3
    CHECK(bits(bvOp(Op::Mod, 0xF9, 2, 8, true)) == 0xFF);  // -7 % 2 == -1
    CHECK(bits(bvOp(Op::Div, 0x80, 0xFF, 8, true)) == 0x80); // -128 / -1 wraps
    CHECK(bits(bvOp(Op::Mod, 0x80, 0xFF, 8, true)) == 0);
    CHECK(bits(bvOp(Op::AShr, 0x80, 1, 8, true)) == 0xC0);
    CHECK(bits(bvOp(Op::AShr, 0x80, 200, 8, true)) == 0xFF);
    CHECK(bits(bvOp(Op::LShr, 0x80, 1, 8, false)) == 0x40);
    CHECK(bits(bvOp(Op::Shl, 0x81, 1, 8, false)) == 0x02);
    CHECK(bits(bvOp(Op::Shl, 0x81, 8, 8, false)) == 0);
    CHECK(bits(mkExtract(mkBV(0xA5, 8), 6, 2)) == 0x09);
    CHECK(bits(mkExpr(Op::Concat, Sort::bv(12, false), {mkBV(0xA, 4), mkBV(0x5C, 8)})) == 0xA5C);
    CHECK(isUnknown(evalConst(bvOp(Op::Div, 1, 0, 8, false))));
}

TEST_CASE("FloatEvaluator keeps an unknown value only where it matters", "[replay]") {
    const std::vector<Value> signals(1); // one unknown signal
    // An evaluator of its own for every expression, so that no check depends on another.
    auto eval = [&](const ExprPtr& e) { return truth(replay::FloatEvaluator(signals).eval(e)); };
    const auto x = mkVar(0, Sort::boolean());
    auto logic = [](Op op, const ExprPtr& l, const ExprPtr& r) {
        return mkExpr(op, Sort::boolean(), {l, r});
    };
    CHECK(eval(logic(Op::LogAnd, x, mkFalse())) == false);
    CHECK(eval(logic(Op::LogAnd, mkTrue(), x)) == std::nullopt);
    CHECK(eval(logic(Op::LogOr, x, mkTrue())) == true);
    CHECK(eval(logic(Op::LogOr, x, mkFalse())) == std::nullopt);
    CHECK(eval(mkExpr(Op::Ite, Sort::boolean(), {mkTrue(), mkTrue(), x})) == true);
    CHECK(eval(mkExpr(Op::Ite, Sort::boolean(), {x, mkTrue(), mkFalse()})) == std::nullopt);
}

TEST_CASE("FloatEvaluator keeps the expressions that it remembers alive", "[replay]") {
    const std::vector<Value> none;
    replay::FloatEvaluator evaluator(none);
    // Otherwise a later expression could get the address, and with it the result, of a freed one.
    ExprPtr e = mkNot(mkFalse());
    const std::weak_ptr<const Expr> remembered = e;
    CHECK(truth(evaluator.eval(e)) == true);
    e.reset();
    CHECK_FALSE(remembered.expired());

    // The same with temporaries, which all have the same size.
    for (uint64_t i = 0; i < 100; ++i) {
        const auto sum = std::get<std::vector<bool>>(evaluator.eval(bvOp(Op::Add, i, 1, 8, false)));
        CHECK(bvToU64(sum) == i + 1);
    }
}
