// SPDX-License-Identifier: MIT
//
// Multi-clock mode against oracles that do not use the frontend's clock lowering:
//   - assertion verdicts computed directly from random waveforms (docs/SEMANTICS.md §3)
//   - agreement between single-clock and multi-clock mode on designs that both accept

#include "bmc.hpp"
#include "convert.hpp"
#include "frontend.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace formalrnm;

namespace {

ir::TransitionSystem load(const std::string& path, bool multiClock) {
    auto elab = elaborate({.files = {path}});
    INFO(elab.diagnostics);
    REQUIRE(elab.ok());
    ConvertOptions opts;
    opts.multiClock = multiClock;
    return convert(*elab.design, opts);
}

ir::TransitionSystem compile(const std::string& sv, bool multiClock) {
    static int counter = 0;
    const auto path = std::filesystem::temp_directory_path() /
                      ("formalrnm_mc_oracle_" + std::to_string(std::random_device{}()) + "_" +
                       std::to_string(++counter) + ".sv");
    std::ofstream(path) << sv;
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove(p, ec);
        }
    } cleanup{path};
    return load(path.string(), multiClock);
}

constexpr int kTicks = 14;

/// Input values per tick. Several inputs may change in the same tick.
struct Waves {
    std::vector<bool> ca, cb, a, b, r;
};

Waves randomWaves(std::mt19937& rng) {
    Waves w;
    auto fill = [&](std::vector<bool>& v, unsigned togglePercent) {
        bool cur = rng() % 2;
        for (int t = 0; t < kTicks; ++t) {
            v.push_back(cur);
            if (rng() % 100 < togglePercent)
                cur = !cur;
        }
    };
    fill(w.ca, 75);
    fill(w.cb, 60);
    fill(w.a, 40);
    fill(w.b, 40);
    fill(w.r, 25);
    if (rng() % 3 == 0)
        std::fill(w.r.begin(), w.r.end(), false);
    return w;
}

/// Ticks at which `clk` has the given edge. Tick 0 has no preceding value, hence no edge.
std::vector<int> edges(const std::vector<bool>& clk, bool rising) {
    std::vector<int> out;
    for (int t = 1; t < kTicks; ++t) {
        if (clk[t] != clk[t - 1] && clk[t] == rising)
            out.push_back(t);
    }
    return out;
}

struct Clocking {
    std::string event;
    std::vector<int> ticks;
};

struct Oracle {
    std::string name;
    std::string text;
    std::optional<int> firstFail;
};

/// Expected results of a set of assertions under one clock. `e` are the clock's edge ticks; all
/// values are sampled one tick earlier, while the disable condition is seen at every tick.
std::vector<Oracle> oracles(const std::string& tag, const Clocking& clk, const Waves& w) {
    const auto& e = clk.ticks;
    auto a = [&](size_t k) { return bool(w.a[e[k] - 1]); };
    auto b = [&](size_t k) { return bool(w.b[e[k] - 1]); };
    // No disable at any tick of an attempt that spans the edges `from` to `to`.
    auto live = [&](size_t from, size_t to) {
        for (int t = e[from]; t <= e[to]; ++t) {
            if (w.r[t])
                return false;
        }
        return true;
    };
    auto first = [&](size_t from, const std::function<bool(size_t)>& fails) -> std::optional<int> {
        for (size_t k = from; k < e.size(); ++k) {
            if (fails(k))
                return e[k];
        }
        return std::nullopt;
    };
    auto prop = [&](const std::string& body) {
        return "assert property (@(" + clk.event + ") disable iff (r) " + body + ");";
    };
    return {
        {tag + "_now", prop("a || b"),
         first(0, [&](size_t k) { return live(k, k) && !a(k) && !b(k); })},
        {tag + "_impl", prop("a |-> b"),
         first(0, [&](size_t k) { return live(k, k) && a(k) && !b(k); })},
        {tag + "_rose", prop("$rose(a) |-> b"),
         first(1, [&](size_t k) { return live(k, k) && !a(k - 1) && a(k) && !b(k); })},
        {tag + "_past", prop("$past(a) || b"),
         first(1, [&](size_t k) { return live(k, k) && !a(k - 1) && !b(k); })},
        {tag + "_past3", prop("a == $past(a, 3)"),
         first(3, [&](size_t k) { return live(k, k) && a(k) != a(k - 3); })},
        {tag + "_next", prop("a |=> b"),
         first(1, [&](size_t k) { return live(k - 1, k) && a(k - 1) && !b(k); })},
        {tag + "_two", prop("a |-> ##2 b"),
         first(2, [&](size_t k) { return live(k - 2, k) && a(k - 2) && !b(k); })},
        {tag + "_win", prop("a |-> ##[1:2] b"),
         first(2, [&](size_t k) { return live(k - 2, k) && a(k - 2) && !b(k - 1) && !b(k); })},
        {tag + "_stable_next", prop("$stable(a) |=> b"),
         first(2, [&](size_t k) { return live(k - 1, k) && a(k - 1) == a(k - 2) && !b(k); })},
    };
}

const PropertyResult& resultOf(const CheckReport& rep, const std::string& name) {
    auto it = std::find_if(rep.results.begin(), rep.results.end(),
                           [&](const PropertyResult& r) { return r.name == name; });
    REQUIRE(it != rep.results.end());
    return *it;
}

} // namespace

TEST_CASE("Multi-clock assertions fail exactly where the waveforms say", "[multiclock][oracle]") {
    std::mt19937 rng(0xC10C4u);
    int failing = 0, passing = 0;

    for (int trial = 0; trial < 8; ++trial) {
        const Waves w = randomWaves(rng);

        // `div` toggles on every rising edge of `ca`, starting low: its rising edges are every
        // second one, in the same tick.
        const auto rise = edges(w.ca, true);
        std::vector<int> divRise;
        for (size_t i = 0; i < rise.size(); i += 2)
            divRise.push_back(rise[i]);
        std::vector<int> any = edges(w.ca, true);
        const auto fall = edges(w.ca, false);
        any.insert(any.end(), fall.begin(), fall.end());
        std::sort(any.begin(), any.end());

        // Immediate assertions: settled values in combinational code, and in a clocked block the
        // values from before the edge.
        auto firstTick = [&](const std::function<bool(int)>& fails) -> std::optional<int> {
            for (int t = 0; t < kTicks; ++t) {
                if (fails(t))
                    return t;
            }
            return std::nullopt;
        };
        const std::vector<Oracle> immediate = {
            {"i_comb", "", firstTick([&](int t) { return !w.a[t] && !w.b[t] && !w.r[t]; })},
            {"i_clocked", "", firstTick([&](int t) {
                 return t > 0 && !w.cb[t - 1] && w.cb[t] && w.a[t - 1] && w.b[t - 1];
             })},
        };

        // Each input follows a shift register; `last` marks the final tick.
        std::ostringstream stimulus;
        stimulus << "module waves (input logic tick, ca, cb, a, b, r);\n";
        const auto shiftRegister = [&](const std::string& name, const std::vector<bool>& values) {
            stimulus << "  logic [" << kTicks << ":0] " << name << ";\n  initial " << name << " = "
                     << kTicks + 1 << "'b";
            for (int t = kTicks - 1; t >= 0; --t)
                stimulus << values[t];
            stimulus << "0;\n  always @(tick) " << name << " <= " << name << " >> 1;\n";
        };
        std::vector<bool> last(kTicks, false);
        last.back() = true;
        shiftRegister("w_ca", w.ca);
        shiftRegister("w_cb", w.cb);
        shiftRegister("w_a", w.a);
        shiftRegister("w_b", w.b);
        shiftRegister("w_r", w.r);
        shiftRegister("last", last);
        stimulus << "  always_comb begin\n"
                 << "    assume ({ca, cb, a, b, r} == {w_ca[0], w_cb[0], w_a[0], w_b[0], w_r[0]});\n"
                 << "    i_comb: assert (a || b || r);\n"
                 << "    c_end: cover (last[0]);\n  end\n"
                 << "  logic div;\n  initial div = 1'b0;\n"
                 << "  always @(posedge ca) div <= ~div;\n"
                 << "  always @(posedge cb) i_clocked: assert (!(a && b));\n";

        // Two clocks per module (solving time grows faster than the number of assertions), with
        // cone-of-influence reduction on for one module and off for the other.
        using Clockings = std::vector<std::pair<std::string, Clocking>>;
        const std::vector<Clockings> modules = {
            {{"ca", {"posedge ca", rise}}, {"cb", {"negedge cb", edges(w.cb, false)}}},
            {{"div", {"posedge div", divRise}}, {"any", {"edge ca", any}}},
        };
        for (size_t m = 0; m < modules.size(); ++m) {
            const bool coi = (trial + m) % 2 == 0;
            std::vector<Oracle> expect = immediate;
            std::string sv = stimulus.str();
            for (const auto& [tag, clk] : modules[m]) {
                for (auto& o : oracles(tag, clk, w)) {
                    sv += "  " + o.name + ": " + o.text + "\n";
                    expect.push_back(std::move(o));
                }
            }
            sv += "endmodule\n";
            INFO(sv);

            const auto rep =
                check(compile(sv, /*multiClock=*/true),
                      {.depth = kTicks, .enableCoi = coi, .checkVacuity = false, .jobs = 1});
            CHECK(resultOf(rep, "c_end").status == CheckStatus::Covered);
            for (const auto& o : expect) {
                INFO("trial " << trial << " " << o.name << " coi " << coi);
                const auto& res = resultOf(rep, o.name);
                CHECK(res.status == (o.firstFail ? CheckStatus::Fail : CheckStatus::Pass));
                if (o.firstFail && res.cex)
                    CHECK(res.cex->failCycle == static_cast<uint32_t>(*o.firstFail));
                ++(o.firstFail ? failing : passing);
            }
        }
    }
    std::cout << "[MULTICLOCK ORACLE] failing=" << failing << " passing=" << passing << '\n';
    // Guards against waveforms that exercise nothing.
    CHECK(failing >= 80);
    CHECK(passing >= 80);
}

TEST_CASE("Single-clock designs keep their verdicts in multi-clock mode", "[multiclock][modes]") {
    // In multi-clock mode a clock period takes two ticks, inputs may change between edges, and a
    // reset pulse may be shorter than a period. Otherwise the behaviours at clock edges are the
    // same.
    struct Case {
        const char* file;
        uint32_t depth; ///< Single-clock depth at which the design's canaries fail.
    };
    const std::string dir = FORMALRNM_REGRESSION_DESIGNS_DIR;
    int proven = 0, failed = 0;
    for (const Case& c : std::vector<Case>{{"/first_not_reset.sv", 4},
                                           {"/missing_reset_reg.sv", 3},
                                           {"/slew_rate_limiter.sv", 3},
                                           {"/power_sequencer_fsm.sv", 5},
                                           {"/sva_edges_and_delays.sv", 4},
                                           {"/deglitch_3stage.sv", 5},
                                           {"/thermal_shutdown.sv", 4},
                                           {"/unreachable_loop_fsm.sv", 4}}) {
        INFO("design " << c.file);
        const auto single = load(dir + c.file, false);
        const auto multi = load(dir + c.file, true);
        const auto bmc = check(single, {.depth = c.depth, .checkVacuity = false, .jobs = 4});
        const auto ind = check(single, {.depth = 8,
                                        .engine = Engine::KInduction,
                                        .checkVacuity = false,
                                        .jobs = 4});
        const auto mc = check(
            multi, {.depth = 2 * c.depth + 1, .checkVacuity = false, .timeoutMs = 20000, .jobs = 4});
        for (const auto& s : bmc.results) {
            const auto& m = resultOf(mc, s.name);
            INFO("property " << s.name << ": " << toString(s.status) << " vs "
                             << toString(m.status));
            if (s.status == CheckStatus::Fail || s.status == CheckStatus::Covered) {
                CHECK(m.status == s.status);
                ++failed;
            }
            // Fails legitimately: a reset pulse between two clock edges changes the register while
            // no edge sees the reset. Single-clock mode has no such pulse.
            if (s.name == "p_mid_reset_rose_safe") {
                CHECK(m.status == CheckStatus::Fail);
                continue;
            }
            if (resultOf(ind, s.name).status == CheckStatus::Proven) {
                CHECK(m.status == CheckStatus::Pass);
                ++proven;
            }
        }
    }
    CHECK(failed >= 8);
    CHECK(proven >= 10);
}
