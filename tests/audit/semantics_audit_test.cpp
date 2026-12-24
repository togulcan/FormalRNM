// SPDX-License-Identifier: MIT
//
// Operators, domain bridges, functions, and assertions against expected values.

#include "audit_designs.hpp"
#include "trace_validator.hpp"

#include "bmc.hpp"
#include "convert.hpp"
#include "frontend.hpp"
#include "frontend_test_helpers.hpp"
#include "ir.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

using namespace formalrnm;
using namespace formalrnm::audit;

TEST_CASE("Verification audit: differential oracle testing of domain bridges, BV ops, functions, and SVA temporal operators",
          "[audit][oracle]") {
    // --- 1. Exact IEEE 1800 $rtoi (truncate) & implicit real->int (round half away from 0) ---
    {
        struct Case {
            const char* realLit;
            int32_t expectedTrunc;
            int32_t expectedRound;
        };
        const std::vector<Case> cases = {
            {"0.0", 0, 0},     {"0.49", 0, 0},    {"0.5", 0, 1},      {"0.99", 0, 1},
            {"-0.01", 0, 0},   {"-0.49", 0, 0},   {"-0.5", 0, -1},    {"-0.99", 0, -1},
            {"2.5", 2, 3},     {"-2.5", -2, -3},  {"-3.75", -3, -4},  {"7.25", 7, 7},
            {"-12.5", -12, -13}, {"15.5", 15, 16},
        };

        auto fmtS8 = [](int32_t v) -> std::string {
            if (v < 0)
                return "-8'sd" + std::to_string(-v);
            return "8'sd" + std::to_string(v);
        };

        std::ostringstream sv;
        sv << "module bridge_oracle (input logic clk);\n";
        for (size_t i = 0; i < cases.size(); ++i) {
            sv << "  real r" << i << ";\n"
               << "  logic signed [7:0] tr" << i << ", rd" << i << ";\n"
               << "  assign r" << i << " = " << cases[i].realLit << ";\n"
               << "  assign tr" << i << " = $rtoi(r" << i << ");\n"
               << "  assign rd" << i << " = r" << i << ";\n"
               << "  p_tr_" << i << ": assert property (@(posedge clk) tr" << i
               << " == " << fmtS8(cases[i].expectedTrunc) << ");\n"
               << "  p_rd_" << i << ": assert property (@(posedge clk) rd" << i
               << " == " << fmtS8(cases[i].expectedRound) << ");\n";
        }
        // Negative canary: -2.5 truncates to -2, NOT -3.
        sv << "  p_canary_fail: assert property (@(posedge clk) tr9 == -8'sd3);\n"
           << "endmodule\n";

        auto ts = test::convertInline(sv.str());
        TraceValidator validator(ts);
        auto rep = check(ts, {.depth = 2, .engine = Engine::KInduction, .checkVacuity = false});
        for (const auto& r : rep.results) {
            INFO("Bridge oracle prop: " << r.name);
            if (r.name == "p_canary_fail") {
                CHECK(r.status == CheckStatus::Fail);
                REQUIRE(r.cex.has_value());
                CHECK(r.cex->failCycle == 0);
                CHECK(validator.validate(*r.cex, *findPropertyByName(ts, r.name),
                                         TraceValidator::TraceKind::AssertFail)
                          .empty());
            } else {
                CHECK(r.status == CheckStatus::Proven);
            }
        }
    }

    // --- 2. Randomized signed/unsigned BV ops, shifts, and early-return function oracle ---
    {
        std::mt19937 rng(0xF024A1u);
        std::uniform_int_distribution<int> s8Dist(-128, 127);
        std::uniform_int_distribution<int> shDist(0, 7);

        std::ostringstream sv;
        sv << "module bv_and_fn_oracle (input logic clk);\n"
           << "  function automatic int first_neg_idx(input real a [0:3]);\n"
           << "    for (int i = 0; i < 4; i++) begin\n"
           << "      if (a[i] < 0.0) return i;\n"
           << "    end\n"
           << "    return -1;\n"
           << "  endfunction\n";

        for (int tc = 0; tc < 12; ++tc) {
            int8_t a = static_cast<int8_t>(s8Dist(rng));
            int8_t b = static_cast<int8_t>(s8Dist(rng));
            int sh = shDist(rng);

            int8_t sum = static_cast<int8_t>(static_cast<uint8_t>(a) + static_cast<uint8_t>(b));
            int8_t diff = static_cast<int8_t>(static_cast<uint8_t>(a) - static_cast<uint8_t>(b));
            int8_t ashr = static_cast<int8_t>(a >> sh);
            uint8_t lshr = static_cast<uint8_t>(static_cast<uint8_t>(a) >> sh);
            bool slt = (a < b);
            bool ult = (static_cast<uint8_t>(a) < static_cast<uint8_t>(b));

            sv << "  logic signed [7:0] sa" << tc << ", sb" << tc << ", ssum" << tc << ", sdiff"
               << tc << ", sashr" << tc << ";\n"
               << "  logic [7:0] ua" << tc << ", ub" << tc << ", ulshr" << tc << ";\n"
               << "  assign sa" << tc << " = " << static_cast<int>(a) << ";\n"
               << "  assign sb" << tc << " = " << static_cast<int>(b) << ";\n"
               << "  assign ua" << tc << " = 8'd" << static_cast<int>(static_cast<uint8_t>(a))
               << ";\n"
               << "  assign ub" << tc << " = 8'd" << static_cast<int>(static_cast<uint8_t>(b))
               << ";\n"
               << "  assign ssum" << tc << " = sa" << tc << " + sb" << tc << ";\n"
               << "  assign sdiff" << tc << " = sa" << tc << " - sb" << tc << ";\n"
               << "  assign sashr" << tc << " = sa" << tc << " >>> " << sh << ";\n"
               << "  assign ulshr" << tc << " = ua" << tc << " >> " << sh << ";\n"
               << "  p_bv_" << tc << ": assert property (@(posedge clk) "
               << "(ssum" << tc << " == " << static_cast<int>(sum) << ") && "
               << "(sdiff" << tc << " == " << static_cast<int>(diff) << ") && "
               << "(sashr" << tc << " == " << static_cast<int>(ashr) << ") && "
               << "(ulshr" << tc << " == 8'd" << static_cast<int>(lshr) << ") && "
               << "((sa" << tc << " < sb" << tc << ") == 1'b" << (slt ? 1 : 0) << ") && "
               << "((ua" << tc << " < ub" << tc << ") == 1'b" << (ult ? 1 : 0) << "));\n";

            // Also test random 4-element real array through `first_neg_idx`.
            int expectedIdx = -1;
            sv << "  real arr" << tc << " [0:3];\n";
            for (int k = 0; k < 4; ++k) {
                int v = (static_cast<int>(rng() % 7) - 2); // -2..+4
                if (v < 0 && expectedIdx == -1)
                    expectedIdx = k;
                sv << "  assign arr" << tc << "[" << k << "] = " << v << ".0;\n";
            }
            sv << "  int idx" << tc << ";\n"
               << "  assign idx" << tc << " = first_neg_idx(arr" << tc << ");\n"
               << "  p_fn_" << tc << ": assert property (@(posedge clk) idx" << tc
               << " == " << expectedIdx << ");\n";
        }
        sv << "endmodule\n";

        auto ts = test::convertInline(sv.str());
        auto rep = check(ts, {.depth = 2, .engine = Engine::KInduction, .checkVacuity = false});
        for (const auto& r : rep.results) {
            INFO("BV/Fn oracle prop: " << r.name);
            CHECK(r.status == CheckStatus::Proven);
        }
    }

    // --- 3. Randomized waveform differential oracle for SVA temporal operators ---
    // Compares FormalRNM's synthesized SVA monitors (`##N`, `##[m:n]`, `|=>`,
    // `$rose`, `$fell`, standalone `a ##1 b`) against a textbook C++ temporal oracle
    // on 10 random 8-cycle waveforms (verifying status AND exact failCycle!).
    {
        std::mt19937 rng(0x57A123u);
        constexpr int kCycles = 8;

        for (int trial = 0; trial < 10; ++trial) {
            std::vector<bool> a(kCycles), b(kCycles);
            for (int t = 0; t < kCycles; ++t) {
                a[t] = (rng() % 3) == 0; // ~33% high
                b[t] = (rng() % 2) == 0; // ~50% high
            }

            // Compute textbook exact first failure cycle for each SVA property over [0..kCycles-1]:
            //   1. `a |-> ##2 b`: fails at first t >= 2 where a[t-2] && !b[t].
            std::optional<uint32_t> expFixed2;
            for (int t = 2; t < kCycles; ++t) {
                if (a[t - 2] && !b[t]) {
                    expFixed2 = static_cast<uint32_t>(t);
                    break;
                }
            }
            //   2. `a |-> ##[1:2] b`: fails at first t >= 2 where a[t-2] && !b[t-1] && !b[t].
            std::optional<uint32_t> expWin12;
            for (int t = 2; t < kCycles; ++t) {
                if (a[t - 2] && !b[t - 1] && !b[t]) {
                    expWin12 = static_cast<uint32_t>(t);
                    break;
                }
            }
            //   3. `$rose(a) |=> b`: fails at first t >= 2 where (!a[t-2] && a[t-1]) && !b[t].
            std::optional<uint32_t> expRoseNext;
            for (int t = 2; t < kCycles; ++t) {
                if (!a[t - 2] && a[t - 1] && !b[t]) {
                    expRoseNext = static_cast<uint32_t>(t);
                    break;
                }
            }
            //   4. Standalone `assert property (##2 b)`: fails at first t >= 2 where !b[t].
            std::optional<uint32_t> expStandaloneDelay2;
            for (int t = 2; t < kCycles; ++t) {
                if (!b[t]) {
                    expStandaloneDelay2 = static_cast<uint32_t>(t);
                    break;
                }
            }
            //   5. Cover `cover property (a ##[1:2] b)`: first t where (t>=1 && a[t-1] && b[t]) ||
            //      (t>=2 && a[t-2] && b[t]).
            std::optional<uint32_t> expCoverWin12;
            for (int t = 1; t < kCycles; ++t) {
                bool match = (a[t - 1] && b[t]) || (t >= 2 && a[t - 2] && b[t]);
                if (match) {
                    expCoverWin12 = static_cast<uint32_t>(t);
                    break;
                }
            }

            std::ostringstream sv;
            sv << "module sva_wave_oracle (input logic clk);\n"
               << "  logic [3:0] cyc;\n"
               << "  initial cyc = 4'd0;\n"
               << "  always_ff @(posedge clk) cyc <= cyc + 4'd1;\n"
               << "  logic a, b;\n"
               << "  always_comb begin\n"
               << "    a = 1'b0; b = 1'b0;\n"
               << "    case (cyc)\n";
            for (int t = 0; t < kCycles; ++t) {
                sv << "      4'd" << t << ": begin a = 1'b" << (a[t] ? 1 : 0) << "; b = 1'b"
                   << (b[t] ? 1 : 0) << "; end\n";
            }
            sv << "      default: begin a = 1'b0; b = 1'b0; end\n"
               << "    endcase\n"
               << "  end\n"
               << "  p_fixed2:    assert property (@(posedge clk) a |-> ##2 b);\n"
               << "  p_win12:     assert property (@(posedge clk) a |-> ##[1:2] b);\n"
               << "  p_rose_next: assert property (@(posedge clk) $rose(a) |=> b);\n"
               << "  p_delay2:    assert property (@(posedge clk) ##2 b);\n"
               << "  c_win12:     cover  property (@(posedge clk) a ##[1:2] b);\n"
               << "endmodule\n";

            auto ts = test::convertInline(sv.str());
            TraceValidator validator(ts);
            auto rep = check(ts, {.depth = kCycles, .engine = Engine::Bmc, .checkVacuity = false});
            auto repNoCoi = check(ts, {.depth = kCycles,
                                       .engine = Engine::Bmc,
                                       .enableCoi = false,
                                       .checkVacuity = false});

            auto checkAssert = [&](const std::string& name, std::optional<uint32_t> expectedFail) {
                INFO("Trial " << trial << " prop " << name);
                const PropertyResult* rOn = nullptr;
                const PropertyResult* rOff = nullptr;
                for (const auto& r : rep.results)
                    if (r.name == name)
                        rOn = &r;
                for (const auto& r : repNoCoi.results)
                    if (r.name == name)
                        rOff = &r;
                REQUIRE(rOn != nullptr);
                REQUIRE(rOff != nullptr);
                CHECK(rOn->status == rOff->status);
                if (expectedFail) {
                    CHECK(rOn->status == CheckStatus::Fail);
                    REQUIRE(rOn->cex.has_value());
                    CHECK(rOn->cex->failCycle == *expectedFail);
                    CHECK(validator.validate(*rOn->cex, *findPropertyByName(ts, name),
                                             TraceValidator::TraceKind::AssertFail)
                              .empty());
                } else {
                    CHECK(rOn->status == CheckStatus::Pass);
                }
            };

            checkAssert("p_fixed2", expFixed2);
            checkAssert("p_win12", expWin12);
            checkAssert("p_rose_next", expRoseNext);
            checkAssert("p_delay2", expStandaloneDelay2);

            // Check cover property match & exact earliest witness cycle.
            const PropertyResult* cRes = nullptr;
            for (const auto& r : rep.results)
                if (r.name == "c_win12")
                    cRes = &r;
            REQUIRE(cRes != nullptr);
            INFO("Trial " << trial << " cover c_win12");
            if (expCoverWin12) {
                CHECK(cRes->status == CheckStatus::Covered);
                REQUIRE(cRes->cex.has_value());
                CHECK(cRes->cex->failCycle == *expCoverWin12);
                CHECK(validator.validate(*cRes->cex, *findPropertyByName(ts, "c_win12"),
                                         TraceValidator::TraceKind::CoverHit)
                          .empty());
            } else {
                CHECK(cRes->status == CheckStatus::Unreachable);
            }
        }
    }

    // --- 3b. The same for `disable iff`, with a random disable waveform `r` ---
    // An attempt is discarded if `r` is high in any cycle from its start to its end, whereas
    // `$rose` and `$past` keep sampling while `r` is high (IEEE 1800 §16.9.3, §16.12).
    {
        std::mt19937 rng(0xD15AB1Eu);
        constexpr int kCycles = 8;
        size_t failuresUsingDisabledHistory = 0;

        for (int trial = 0; trial < 20; ++trial) {
            std::vector<bool> a(kCycles), b(kCycles), r(kCycles);
            for (int t = 0; t < kCycles; ++t) {
                a[t] = (rng() % 2) == 0;
                b[t] = (rng() % 2) == 0;
                r[t] = (rng() % 5) < 2;
            }
            auto rose = [&](int t) { return !a[t - 1] && a[t]; };
            auto firstFail = [&](int from, auto&& fails) {
                std::optional<uint32_t> out;
                for (int t = from; t < kCycles && !out; ++t) {
                    if (fails(t))
                        out = static_cast<uint32_t>(t);
                }
                return out;
            };
            const std::vector<std::tuple<std::string, std::string, std::optional<uint32_t>>> props =
                {
                    {"d_rose", "$rose(a) |-> b",
                     firstFail(1, [&](int t) { return !r[t] && rose(t) && !b[t]; })},
                    {"d_past2", "a == $past(a, 2)",
                     firstFail(2, [&](int t) { return !r[t] && a[t] != a[t - 2]; })},
                    {"d_next", "a |=> b",
                     firstFail(1, [&](int t) { return !r[t - 1] && !r[t] && a[t - 1] && !b[t]; })},
                    {"d_rose_next", "$rose(a) |=> b",
                     firstFail(2, [&](int t) { return !r[t - 1] && !r[t] && rose(t - 1) && !b[t]; })},
                    {"d_fixed2", "a |-> ##2 b", firstFail(2, [&](int t) {
                         return !r[t - 2] && !r[t - 1] && !r[t] && a[t - 2] && !b[t];
                     })},
                    {"d_win12", "a |-> ##[1:2] b", firstFail(2, [&](int t) {
                         return !r[t - 2] && !r[t - 1] && !r[t] && a[t - 2] && !b[t - 1] && !b[t];
                     })},
                };

            std::ostringstream sv;
            sv << "module sva_disable_oracle (input logic clk);\n"
               << "  logic [3:0] cyc;\n"
               << "  initial cyc = 4'd0;\n"
               << "  always_ff @(posedge clk) cyc <= cyc + 4'd1;\n"
               << "  logic a, b, r;\n"
               << "  always_comb begin\n"
               << "    case (cyc)\n";
            for (int t = 0; t < kCycles; ++t)
                sv << "      4'd" << t << ": begin a = " << a[t] << "; b = " << b[t]
                   << "; r = " << r[t] << "; end\n";
            sv << "      default: begin a = 0; b = 0; r = 1; end\n"
               << "    endcase\n"
               << "  end\n";
            for (const auto& [name, text, expected] : props) {
                sv << "  " << name << ": assert property (@(posedge clk) disable iff (r) " << text
                   << ");\n";
            }
            sv << "endmodule\n";
            INFO(sv.str());

            auto ts = test::convertInline(sv.str());
            TraceValidator validator(ts);
            for (bool coi : {true, false}) {
                auto rep = check(ts, {.depth = kCycles, .enableCoi = coi, .checkVacuity = false});
                REQUIRE(rep.results.size() == props.size());
                for (size_t i = 0; i < props.size(); ++i) {
                    const auto& [name, text, expected] = props[i];
                    const auto& res = rep.results[i];
                    INFO("Trial " << trial << " prop " << name << " coi " << coi);
                    REQUIRE(res.name == name);
                    CHECK(res.status == (expected ? CheckStatus::Fail : CheckStatus::Pass));
                    if (!expected || !res.cex)
                        continue;
                    CHECK(res.cex->failCycle == *expected);
                    CHECK(validator.validate(*res.cex, *findPropertyByName(ts, name),
                                             TraceValidator::TraceKind::AssertFail)
                              .empty());
                    if (name == "d_rose" && r[*expected - 1])
                        ++failuresUsingDisabledHistory;
                }
            }
        }
        // The reset-exit case must really occur in the random waveforms.
        CHECK(failuresUsingDisabledHistory >= 2);
    }

    // --- 4. Targeted coverage of previously unexercised operators & aggregate paths ---
    // Covers: scientific-notation real constants (`1.5e-6`, `-2.5e-5`, `2e6`), real `/`,
    // BV `/`, `%`, `^`, `~^`, `'1`/`'0`, LHS indexed part-select `[i*4 +: 4]`,
    // aggregate ternary (`sel ? net_a : net_b`), and direct member access on function call.
    {
        const std::string sv = R"(
            module extra_ops_oracle (
                input  logic       clk,
                input  logic       sel,
                input  logic [7:0] a,
                input  logic [7:0] b,
                input  real        vin
            );
              typedef struct {
                real V;
                real I;
              } ee_net_t;

              function automatic ee_net_t mk_net(input real v, input real i);
                return '{V: v, I: i};
              endfunction

              real micro_v, neg_micro, mega_v, scaled;
              assign micro_v   = 1.5e-6;
              assign neg_micro = -2.5e-5;
              assign mega_v    = 2.0e+6;
              assign scaled    = vin / 4.0;

              ee_net_t n0, n1, n_mux;
              assign n0 = mk_net(1.8, 0.01);
              assign n1 = mk_net(3.3, 0.02);
              assign n_mux = sel ? n0 : n1;

              real fn_v;
              assign fn_v = mk_net(2.5, 0.1).V;

              logic [7:0] all_ones, all_zeros, x_xor, x_xnor, q_div, r_mod, sliced;
              assign all_ones  = '1;
              assign all_zeros = '0;
              assign x_xor     = a ^ b;
              assign x_xnor    = a ~^ b;
              assign q_div     = 8'd23 / 8'd5;
              assign r_mod     = 8'd23 % 8'd5;

              always_comb begin
                sliced = 8'd0;
                for (int i = 0; i < 2; i++) begin
                  sliced[i*4 +: 4] = a[i*4 +: 4];
                end
              end

              always_comb begin
                a_vin: assume (vin >= 0.0 && vin <= 4.0);
              end

              p_sci:       assert property (@(posedge clk) (micro_v * mega_v == 3.0) && (neg_micro * mega_v == -50.0));
              p_real_div:  assert property (@(posedge clk) scaled >= 0.0 && scaled <= 1.0);
              p_agg_mux:   assert property (@(posedge clk) sel ? (n_mux.V == 1.8 && n_mux.I == 0.01)
                                                               : (n_mux.V == 3.3 && n_mux.I == 0.02));
              p_fn_member: assert property (@(posedge clk) fn_v == 2.5);
              p_unbased:   assert property (@(posedge clk) (all_ones == 8'hFF) && (all_zeros == 8'h00));
              p_xor_xnor:  assert property (@(posedge clk) x_xnor == ~x_xor);
              p_div_mod:   assert property (@(posedge clk) (q_div == 8'd4) && (r_mod == 8'd3));
              p_sliced:    assert property (@(posedge clk) sliced == a);
            endmodule
        )";

        auto ts = test::convertInline(sv);
        auto rep = check(ts, {.depth = 2, .engine = Engine::KInduction, .checkVacuity = false});
        for (const auto& r : rep.results) {
            INFO("Extra ops oracle prop: " << r.name);
            CHECK(r.status == CheckStatus::Proven);
        }
    }
}

TEST_CASE("Verification audit: end-to-end semantic tests for review fixes",
          "[audit][semantics]") {
    // 1. Blocking assignments in clocked blocks + reversed async reset order.
    {
        const std::string sv = R"(
            module blocking_and_rev_rst (
                input  logic       clk,
                input  logic       rst_n,
                input  logic       sel,
                input  real        vin,
                output real        vout,
                output logic [3:0] q_mix
            );
              always @(negedge rst_n or posedge clk) begin
                if (rst_n == 1'b0) begin
                  vout  = 0.5;
                  q_mix = 4'd0;
                end else begin
                  real tmp;
                  tmp  = vin + 1.0;
                  vout = tmp * 2.0;
                  if (sel)
                    q_mix = 4'd3;
                  else
                    q_mix <= 4'd5;
                end
              end

              always_comb assume (vin >= 0.0 && vin <= 1.0);

              p_vout_bounds: assert property (@(posedge clk) disable iff (!rst_n)
                  vout >= 0.5 && vout <= 4.0);
              p_vout_step: assert property (@(posedge clk) disable iff (!rst_n)
                  $past(rst_n) |-> (vout == ($past(vin) + 1.0) * 2.0));
              p_qmix_val: assert property (@(posedge clk) disable iff (!rst_n)
                  $past(rst_n) |-> (q_mix == ($past(sel) ? 4'd3 : 4'd5)));
              p_wrong_vout_fail: assert property (@(posedge clk) disable iff (!rst_n)
                  vout <= 3.0);
            endmodule
        )";

        auto ts = test::convertInline(sv);
        TraceValidator validator(ts);
        auto rep = check(ts, {.depth = 4, .engine = Engine::KInduction, .checkVacuity = false});
        for (const auto& r : rep.results) {
            INFO("Prop: " << r.name);
            if (r.name == "p_wrong_vout_fail") {
                CHECK(r.status == CheckStatus::Fail);
                REQUIRE(r.cex.has_value());
                CHECK(validator.validate(*r.cex, *findPropertyByName(ts, r.name),
                                         TraceValidator::TraceKind::AssertFail)
                          .empty());
            } else {
                CHECK((r.status == CheckStatus::Proven || r.status == CheckStatus::Pass));
            }
        }
    }

    // 2. Gated $past(x, n, gating) semantics verified against exact cycles + trace replay.
    {
        const std::string sv = R"(
            module gated_past_e2e (
                input  logic       clk,
                output logic [3:0] cyc,
                output logic       en,
                output logic [3:0] x
            );
              initial cyc = 4'd0;
              always_ff @(posedge clk) cyc <= cyc + 4'd1;

              // Waveform:
              //   t=0: en=1, x=1
              //   t=1: en=0, x=9  (gated off -> shift reg holds 1)
              //   t=2: en=1, x=2  (at t=2: $past(x,1,en)==1; shifts 2 in)
              //   t=3: en=0, x=8  (at t=3: $past(x,1,en)==2, $past(x,2,en)==1)
              //   t=4: en=1, x=3  (at t=4: $past(x,1,en)==2, $past(x,2,en)==1)
              always_comb begin
                case (cyc)
                  4'd0: begin en = 1'b1; x = 4'd1; end
                  4'd1: begin en = 1'b0; x = 4'd9; end
                  4'd2: begin en = 1'b1; x = 4'd2; end
                  4'd3: begin en = 1'b0; x = 4'd8; end
                  4'd4: begin en = 1'b1; x = 4'd3; end
                  default: begin en = 1'b0; x = 4'd0; end
                endcase
              end

              // At t=2, $past(x,1,en) must be 1 (from t=0), NOT 9 (from ungated t=1)!
              p_gp1_at_t2: assert property (@(posedge clk) (cyc == 4'd2) |-> ($past(x, 1, en) == 4'd1));
              // At t=3 & t=4, $past(x,2,en) must be 1 (from t=0) and $past(x,1,en) must be 2 (from t=2).
              p_gp2_at_t4: assert property (@(posedge clk) (cyc == 4'd4) |->
                  ($past(x, 1, en) == 4'd2 && $past(x, 2, en) == 4'd1));
              // Negative canary: claiming $past(x,1,en) == 9 at t=2 MUST FAIL at cycle 2!
              p_gp1_ungated_fail: assert property (@(posedge clk) (cyc == 4'd2) |->
                  ($past(x, 1, en) == 4'd9));
            endmodule
        )";

        auto ts = test::convertInline(sv);
        TraceValidator validator(ts);
        auto rep = check(ts, {.depth = 6, .engine = Engine::Bmc, .checkVacuity = false});
        for (const auto& r : rep.results) {
            INFO("Gated $past prop: " << r.name);
            if (r.name == "p_gp1_ungated_fail") {
                CHECK(r.status == CheckStatus::Fail);
                REQUIRE(r.cex.has_value());
                CHECK(r.cex->failCycle == 2);
                CHECK(validator.validate(*r.cex, *findPropertyByName(ts, r.name),
                                         TraceValidator::TraceKind::AssertFail)
                          .empty());
            } else {
                CHECK(r.status == CheckStatus::Pass);
            }
        }
    }

    // 3. `restrict property`, `initial` + `always @*` order independence, module var initializers,
    //    no name-based reset on `burst`, and acyclic bit-slice chain.
    {
        const std::string sv = R"(
            module misc_review_fixes (
                input  logic       clk,
                input  logic       burst,
                input  logic       a,
                input  real        vin,
                output logic       x_before,
                output logic       x_after,
                output logic [3:0] cnt_burst,
                output real        v_init_reg,
                output real        v_init_const,
                output logic [2:0] chain
            );
              restrict property (@(posedge clk) vin >= 1.0 && vin <= 2.0);

              initial x_before = 1'b0;
              always @* x_before = a;

              always @* x_after = a;
              initial x_after = 1'b0;

              always_ff @(posedge clk) begin
                if (burst) cnt_burst <= 4'd0;
                else       cnt_burst <= cnt_burst + 4'd1;
              end

              real v_reg = 1.25;
              real k_val = 2.5;
              always_ff @(posedge clk) v_reg <= v_reg + 0.25;
              assign v_init_reg   = v_reg;
              assign v_init_const = k_val;

              assign chain[0] = a;
              assign chain[1] = chain[0];
              assign chain[2] = chain[1];

              p_restrict_works:   assert property (@(posedge clk) vin >= 1.0 && vin <= 2.0);
              p_init_order_indep: assert property (@(posedge clk) x_before == a && x_after == a);
              p_var_init_const:   assert property (@(posedge clk) v_init_const == 2.5);
              p_var_init_reg:     assert property (@(posedge clk) v_init_reg >= 1.25);
              p_chain_ok:         assert property (@(posedge clk) chain[2] == a);
              // `burst` is NOT a reset, so `cnt_burst` is unconstrained at cycle 0 -> MUST FAIL!
              p_burst_not_reset_fail: assert property (@(posedge clk) cnt_burst == 4'd0);
            endmodule
        )";

        auto ts = test::convertInline(sv);
        CHECK(ts.warnings.size() == 2); // x_before and x_after combinational-supersedes-init warnings
        TraceValidator validator(ts);
        auto rep = check(ts, {.depth = 4, .engine = Engine::KInduction, .checkVacuity = false});
        CHECK(rep.warnings.size() >= 2);
        for (const auto& r : rep.results) {
            INFO("Misc fix prop: " << r.name);
            if (r.name == "p_burst_not_reset_fail") {
                CHECK(r.status == CheckStatus::Fail);
                REQUIRE(r.cex.has_value());
                CHECK(r.cex->failCycle == 0);
                CHECK(validator.validate(*r.cex, *findPropertyByName(ts, r.name),
                                         TraceValidator::TraceKind::AssertFail)
                          .empty());
            } else {
                CHECK(r.status == CheckStatus::Proven);
            }
        }
    }
}
