// SPDX-License-Identifier: MIT
//
// Real arithmetic over multiplexers. The frontend distributes operators over conditionals, merges
// conditionals with equal conditions and drops branches that a condition excludes, to keep the
// problem linear. Here the exact value of random expressions is computed for every selector value,
// and must be proven (and any other value refuted).

#include "bmc.hpp"
#include "convert.hpp"
#include "frontend.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <numeric>
#include <random>
#include <string>
#include <vector>

using namespace formalrnm;

namespace {

struct Rat {
    int64_t num = 0, den = 1;
    Rat(int64_t n, int64_t d = 1) : num(n), den(d) {
        const int64_t g = std::gcd(num, den) * (den < 0 ? -1 : 1);
        num /= g;
        den /= g;
    }
    friend Rat operator+(Rat a, Rat b) { return {a.num * b.den + b.num * a.den, a.den * b.den}; }
    friend Rat operator-(Rat a, Rat b) { return a + Rat{-b.num, b.den}; }
    friend Rat operator*(Rat a, Rat b) { return {a.num * b.num, a.den * b.den}; }
    friend Rat operator/(Rat a, Rat b) { return a * Rat{b.den, b.num}; }
    friend bool operator<(Rat a, Rat b) { return a.num * b.den < b.num * a.den; }
    friend bool operator==(Rat a, Rat b) = default;
};

/// `at(sel)` is the value when the four selector bits have the value `sel`.
struct Real {
    std::string text;
    std::function<Rat(unsigned)> at;
};
struct Cond {
    std::string text;
    std::function<bool(unsigned)> at;
};

class Generator {
public:
    explicit Generator(uint32_t seed) : rng_(seed) {}

    /// Constants and multiplexers of constants.
    Real constant(int depth) {
        if (depth == 0 || pick(3) == 0) {
            const int quarters = pick(33) - 16;
            const std::string text = (quarters < 0 ? "(-" : "(") +
                                     std::to_string(std::abs(quarters) / 4) + "." +
                                     std::vector<std::string>{"0", "25", "5",
                                                              "75"}[std::abs(quarters) % 4] +
                                     ")";
            return {text, [quarters](unsigned) { return Rat{quarters, 4}; }};
        }
        const Real a = constant(depth - 1), b = constant(depth - 1);
        if (pick(4) == 0)
            return {"(" + a.text + " + " + b.text + ")",
                    [=](unsigned s) { return a.at(s) + b.at(s); }};
        return mux(a, b);
    }

    Real value(int depth) {
        if (depth == 0) {
            switch (pick(3)) {
                case 0: return {"x", [](unsigned) { return Rat{3, 2}; }};
                case 1: return {"y", [](unsigned) { return Rat{-5, 4}; }};
                default: return constant(1);
            }
        }
        const Real a = value(depth - 1);
        switch (pick(8)) {
            case 0: {
                const Real b = value(depth - 1);
                return {"(" + a.text + " + " + b.text + ")",
                        [=](unsigned s) { return a.at(s) + b.at(s); }};
            }
            case 1: {
                const Real b = value(depth - 1);
                return {"(" + a.text + " - " + b.text + ")",
                        [=](unsigned s) { return a.at(s) - b.at(s); }};
            }
            case 2: {
                const Real c = constant(2);
                return {"(" + a.text + " * " + c.text + ")",
                        [=](unsigned s) { return a.at(s) * c.at(s); }};
            }
            case 3: {
                const Real c = constant(2);
                return {"(" + c.text + " * " + a.text + ")",
                        [=](unsigned s) { return a.at(s) * c.at(s); }};
            }
            case 4: {
                // The guard excludes the division by zero.
                const Real g = constant(2);
                return {"(" + g.text + " != 0.0 ? " + a.text + " / " + g.text + " : 1.0)",
                        [=](unsigned s) { return g.at(s) == Rat{0} ? Rat{1} : a.at(s) / g.at(s); }};
            }
            case 5: return {"(-" + a.text + ")", [=](unsigned s) { return Rat{0} - a.at(s); }};
            default: return mux(a, value(depth - 1));
        }
    }

    Cond condition(int depth) {
        const int i = pick(4), j = pick(4);
        const std::string ci = "s[" + std::to_string(i) + "]", cj = "s[" + std::to_string(j) + "]";
        const auto bit = [](unsigned s, int k) { return ((s >> k) & 1u) != 0; };
        switch (pick(depth > 0 ? 10 : 7)) {
            case 0: return {"!" + ci, [=](unsigned s) { return !bit(s, i); }};
            case 1: return {"(" + ci + " && " + cj + ")",
                            [=](unsigned s) { return bit(s, i) && bit(s, j); }};
            case 2: return {"(" + ci + " || " + cj + ")",
                            [=](unsigned s) { return bit(s, i) || bit(s, j); }};
            case 3: return {"!(" + ci + " || !" + cj + ")",
                            [=](unsigned s) { return !(bit(s, i) || !bit(s, j)); }};
            case 4: return {"w" + std::to_string(i), [=](unsigned s) { return bit(s, i); }};
            case 5: return {"n" + std::to_string(i), [=](unsigned s) { return !bit(s, i); }};
            case 6: return {ci, [=](unsigned s) { return bit(s, i); }};
            case 7: {
                const Real a = constant(1), b = constant(1);
                return {"(" + a.text + " < " + b.text + ")",
                        [=](unsigned s) { return a.at(s) < b.at(s); }};
            }
            case 8: {
                const Real a = value(depth - 1), b = constant(1);
                return {"(" + a.text + " <= " + b.text + ")",
                        [=](unsigned s) { return !(b.at(s) < a.at(s)); }};
            }
            default: {
                const Cond a = condition(0), b = condition(0);
                return {"(" + a.text + " ? " + b.text + " : !(" + b.text + "))",
                        [=](unsigned s) { return a.at(s) ? b.at(s) : !b.at(s); }};
            }
        }
    }

    int pick(int n) { return static_cast<int>(rng_() % static_cast<unsigned>(n)); }

private:
    Real mux(const Real& a, const Real& b) {
        const Cond c = condition(1);
        return {"(" + c.text + " ? " + a.text + " : " + b.text + ")",
                [=](unsigned s) { return c.at(s) ? a.at(s) : b.at(s); }};
    }

    std::mt19937 rng_;
};

/// `e` has the given value for each selector value. Written without division, which is exact.
std::string equalsTable(const std::string& e, const std::vector<Rat>& table) {
    std::string text;
    for (size_t s = 0; s < table.size(); ++s) {
        text += (s ? " && " : "") + std::string("(s != 4'd") + std::to_string(s) + " || " + e +
                " * " + std::to_string(table[s].den) + ".0 == " + std::to_string(table[s].num) +
                ".0)";
    }
    return text;
}

} // namespace

TEST_CASE("Real expressions over multiplexers have their exact value", "[reals][oracle]") {
    constexpr int kPerModule = 8;
    const auto path = std::filesystem::temp_directory_path() /
                      ("formalrnm_real_mux_" + std::to_string(std::random_device{}()) + ".sv");
    int distinct = 0;
    for (uint32_t seed = 1; seed <= 40; ++seed) {
        Generator gen(seed);
        std::string sv = "module mux (input logic clk, input logic [3:0] s, input real x, y);\n";
        for (int i = 0; i < 4; ++i) {
            const std::string n = std::to_string(i);
            sv += "  wire w" + n + " = s[" + n + "];\n  wire n" + n + " = !w" + n + ";\n";
        }
        sv += "  always_comb assume (x == 1.5 && y == -1.25);\n";
        for (int i = 0; i < kPerModule; ++i) {
            // As one expression, or with an intermediate value that is assigned before an `if`
            // and read in its branches and after it.
            const Real first = gen.value(2), scale = gen.constant(2), offset = gen.value(1);
            const Cond branch = gen.condition(1);
            const bool asStatements = gen.pick(2) != 0;
            Real e = gen.value(3);
            if (asStatements) {
                e.at = [=](unsigned s) {
                    const Rat t = first.at(s);
                    return (branch.at(s) ? t * scale.at(s) : t + offset.at(s)) - t;
                };
            }
            std::vector<Rat> table;
            for (unsigned s = 0; s < 16; ++s)
                table.push_back(e.at(s));
            distinct += !(table.front() == table.back());
            std::vector<Rat> wrong = table;
            auto& entry = wrong[static_cast<size_t>(gen.pick(16))];
            entry = entry + Rat{1, 4};
            const std::string n = std::to_string(i);
            sv += "  real e" + n + ", t" + n + ";\n";
            if (asStatements) {
                sv += "  always_comb begin\n    t" + n + " = " + first.text + ";\n    if (" +
                      branch.text + ") e" + n + " = t" + n + " * " + scale.text + ";\n    else e" +
                      n + " = t" + n + " + " + offset.text + ";\n    e" + n + " = e" + n + " - t" +
                      n + ";\n  end\n";
            } else {
                sv += "  assign e" + n + " = " + e.text + ";\n";
            }
            sv += "  always_comb p_right" + n + ": assert (" + equalsTable("e" + n, table) + ");\n";
            sv += "  always_comb p_wrong" + n + ": assert (" + equalsTable("e" + n, wrong) + ");\n";
        }
        sv += "endmodule\n";
        INFO("seed " << seed << "\n" << sv);
        std::ofstream(path) << sv;
        auto elab = elaborate({.files = {path.string()}});
        INFO(elab.diagnostics);
        REQUIRE(elab.ok());
        const auto rep = check(convert(*elab.design),
                               {.depth = 1, .checkVacuity = false, .timeoutMs = 60000, .jobs = 1});
        REQUIRE(rep.results.size() == 2 * kPerModule);
        for (const auto& r : rep.results) {
            INFO(r.name);
            CHECK(std::string(toString(r.status)) ==
                  (r.name.starts_with("p_right") ? "PASS" : "FAIL"));
        }
    }
    std::filesystem::remove(path);
    std::cout << "[REAL ORACLE] expressions=" << 40 * kPerModule << " selector-dependent="
              << distinct << '\n';
    CHECK(distinct >= 100);
}
