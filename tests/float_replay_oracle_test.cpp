// SPDX-License-Identifier: MIT
//
// Floating-point replay of real expressions against slang's constant evaluation, which computes
// with 64-bit floating-point numbers like a simulator. Results must agree to the last bit.

#include "convert.hpp"
#include "float_evaluator.hpp"
#include "frontend.hpp"
#include "frontend_test_helpers.hpp"
#include "ir.hpp"

#include <slang/ast/EvalContext.h>
#include <slang/ast/Expression.h>
#include <slang/ast/expressions/AssignmentExpressions.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/symbols/InstanceSymbols.h>
#include <slang/ast/symbols/MemberSymbols.h>
#include <slang/numeric/ConstantValue.h>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <iostream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace formalrnm;
using replay::Value;

namespace {

constexpr int kReals = 6;
constexpr int kInts = 3;

/// Random expressions over real operands `@r0`, `@r1`, ... and integer operands `@i0`, ...
class RealExprGen {
public:
    explicit RealExprGen(uint64_t seed) : rng_(seed) {}

    size_t pick(size_t n) { return static_cast<size_t>(rng_() % n); }

    std::string literal() {
        // Hardly any of these is exact in binary.
        std::string s = std::to_string(pick(20)) + "." + std::to_string(1 + pick(999));
        return pick(5) == 0 ? s + "e-" + std::to_string(1 + pick(9)) : s;
    }

    std::string expr(int depth) {
        if (depth == 0)
            return pick(3) == 0 ? literal() : "@r" + std::to_string(pick(kReals));
        auto sub = [&] { return expr(depth - 1); };
        switch (pick(12)) {
            case 0:
            case 1: return "(" + sub() + " + " + sub() + ")";
            case 2:
            case 3: return "(" + sub() + " - " + sub() + ")";
            case 4: return "(" + sub() + " * " + sub() + ")";
            case 5: return "(" + sub() + " * " + literal() + " * " + literal() + ")";
            case 6: return "(" + sub() + " / " + literal() + ")";
            case 7: return "(" + sub() + " / " + sub() + ")";
            case 8: return "(-" + sub() + ")";
            case 9: return "(" + sub() + " < " + sub() + " ? " + sub() + " : " + sub() + ")";
            case 10: return "($itor(@i" + std::to_string(pick(kInts)) + ") * " + literal() + ")";
            default: return "($itor($rtoi(" + sub() + ") % 1000) + " + sub() + ")";
        }
    }

private:
    std::mt19937_64 rng_;
};

std::string replaceAll(std::string text, char from, const std::string& to) {
    for (size_t p = text.find(from); p != std::string::npos; p = text.find(from, p + to.size()))
        text.replace(p, 1, to);
    return text;
}

struct Tally {
    int compared = 0;
    int mismatches = 0;
    int undefined = 0; ///< `$rtoi` of an infinity, for which only slang has a value.
    std::string firstMismatch;
};

/// Evaluates all wires of `ts`, given in source order, and compares them with `expected`.
Tally compareWires(const ir::TransitionSystem& ts, const std::map<std::string, double>& expected,
                   const std::map<std::string, Value>& inputs) {
    std::vector<Value> values(ts.signals.size());
    for (const auto& [name, value] : inputs) {
        if (const auto id = ts.find(name))
            values[*id] = value;
    }
    replay::FloatEvaluator evaluator(values);
    Tally tally;
    for (const auto& [name, value] : expected) {
        const auto id = ts.find(name);
        REQUIRE(id.has_value());
        const auto* actual = std::get_if<double>(&evaluator.eval(ts.signals[*id].def));
        if (!actual) {
            ++tally.undefined;
            continue;
        }
        ++tally.compared;
        if (*actual != value && ++tally.mismatches == 1) {
            std::ostringstream os;
            os.precision(17);
            os << name << ": expected " << value << ", got " << *actual;
            tally.firstMismatch = os.str();
        }
    }
    return tally;
}

} // namespace

TEST_CASE("Replay computes reals exactly like slang", "[oracle][replay]") {
    constexpr int kSeeds = 8;
    constexpr int kTrials = 150;
    Tally replayed;
    Tally rewritten;
    for (uint64_t seed = 1; seed <= kSeeds; ++seed) {
        INFO("seed " << seed);
        RealExprGen gen(seed);

        // `c*` are constants and `d*` inputs with the same values, so that the expressions are
        // folded during conversion in one case and evaluated later in the other.
        std::ostringstream ports, body;
        std::map<std::string, Value> inputs;
        for (int i = 0; i < kReals; ++i) {
            const std::string text = gen.literal();
            ports << (i ? ", " : "") << "input real dr" << i;
            body << "  localparam real cr" << i << " = " << text << ";\n";
            inputs["dr" + std::to_string(i)] = std::stod(text);
        }
        for (int i = 0; i < kInts; ++i) {
            const auto value = static_cast<uint32_t>(gen.pick(1u << 16));
            ports << ", input logic [15:0] di" << i;
            body << "  localparam logic [15:0] ci" << i << " = 16'd" << value << ";\n";
            std::vector<bool> bits(16);
            for (uint32_t b = 0; b < 16; ++b)
                bits[b] = ((value >> b) & 1u) != 0;
            inputs["di" + std::to_string(i)] = bits;
        }
        for (int t = 0; t < kTrials; ++t) {
            const std::string text = gen.expr(1 + static_cast<int>(gen.pick(4)));
            for (const char* p : {"c", "d"}) {
                body << "  real " << p << "o" << t << "; assign " << p << "o" << t << " = "
                     << replaceAll(text, '@', p) << ";\n";
            }
        }
        const auto design = test::elaborateInline("module oracle(" + ports.str() + ");\n" +
                                                  body.str() + "endmodule\n");

        std::map<std::string, double> expected;
        slang::ast::EvalContext evalCtx(design->top());
        for (const auto& member : design->top().body.members()) {
            if (member.kind != slang::ast::SymbolKind::ContinuousAssign)
                continue;
            const auto& assign = member.as<slang::ast::ContinuousAssignSymbol>()
                                     .getAssignment()
                                     .as<slang::ast::AssignmentExpression>();
            const std::string name(
                assign.left().as<slang::ast::ValueExpressionBase>().symbol.name);
            if (name[0] != 'c')
                continue;
            const auto cv = assign.right().eval(evalCtx);
            REQUIRE(cv.isReal());
            const double value = cv.real();
            if (!std::isfinite(value)) // infinity minus infinity is not even equal to itself
                continue;
            expected[name] = value;
            expected["d" + name.substr(1)] = value;
        }

        AstConverter converter(*design);
        const Tally a = compareWires(converter.convertForReplay(), expected, inputs);
        const Tally b = compareWires(converter.convert(), expected, inputs);
        INFO(a.firstMismatch << "\n" << body.str());
        CHECK(a.mismatches == 0);
        replayed.compared += a.compared;
        replayed.undefined += a.undefined;
        rewritten.mismatches += b.mismatches;
    }
    std::cout << "compared " << replayed.compared << " real results; the system for proofs differs "
              << "in " << rewritten.mismatches << " of them\n";
    CHECK(replayed.compared > kSeeds * kTrials);
    CHECK(replayed.undefined * 100 < replayed.compared);
    // The rewriting for proofs is exact and must not be used for a replay. If it agreed as well,
    // this test could not tell the two apart.
    CHECK(rewritten.mismatches > 0);
}
