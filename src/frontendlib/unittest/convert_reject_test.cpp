// SPDX-License-Identifier: MIT
// Unit tests for the conversion of SystemVerilog to the IR: constructs that must
// be refused.

#include "convert.hpp"
#include "frontend_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <string>
#include <vector>

using namespace formalrnm;
using namespace formalrnm::ir;
using namespace formalrnm::test;
using Catch::Matchers::ContainsSubstring;

TEST_CASE("convert strictly rejects always_latch, event-driven always, delays, negedge/multi-clock, blocking in always_ff, multi-driver, and comb loops",
          "[convert][soundness][error]") {
    // 1. always_latch (§3.2)
    CHECK_THROWS_AS(convertInline(R"(
        module latch_m (input logic en, input logic [3:0] d, output logic [3:0] l);
          always_latch begin
            if (en) l = d;
          end
        endmodule
    )"),
                    ConvertError);

    // 2. Level-sensitive block that keeps an old value when an unlisted signal changes (§3.3)
    CHECK_THROWS_AS(convertInline(R"(
        module ev_rnm (input real vin, gain, output real vout);
          always @(vin) vout = gain * vin;
        endmodule
    )"),
                    ConvertError);

    // 3. Blocking assignment (=) to module-level variable inside clocked always_ff is modeled
    //    as next-state (active-before-NBA), never silently dropped as a free input.
    {
        auto tsBlk = convertInline(R"(
            module blk_in_ff (input logic clk, input logic [3:0] d, output logic [3:0] t, output logic [3:0] q);
              always_ff @(posedge clk) begin
                t = d + 4'd1;
                q <= t;
              end
            endmodule
        )");
        auto idT = tsBlk.find("t");
        auto idQ = tsBlk.find("q");
        REQUIRE(idT.has_value());
        REQUIRE(idQ.has_value());
        CHECK(tsBlk.signals[*idT].kind == SignalKind::State);
        CHECK(tsBlk.signals[*idT].next != nullptr);
        CHECK(tsBlk.signals[*idQ].kind == SignalKind::State);
        CHECK(tsBlk.signals[*idQ].next != nullptr);
    }

    // 4. Non-blocking assignment (<=) inside always_comb
    CHECK_THROWS_AS(convertInline(R"(
        module nba_in_comb (input logic a, output logic y);
          always_comb y <= a;
        endmodule
    )"),
                    ConvertError);

    // 5. #delay in always and initial throws ConvertError; intra-assignment <= #1 warns.
    CHECK_THROWS_AS(convertInline(R"(
        module dly_always (output logic clk);
          always #5 clk = ~clk;
        endmodule
    )"),
                    ConvertError);
    CHECK_THROWS_AS(convertInline(R"(
        module dly_init (output logic rst_n);
          initial begin
            #5 rst_n = 1'b1;
          end
        endmodule
    )"),
                    ConvertError);
    {
        auto tsIntra = convertInline(R"(
            module dly_intra (input logic clk, input logic d, output logic q);
              always_ff @(posedge clk) q <= #1 d;
            endmodule
        )");
        CHECK_FALSE(tsIntra.warnings.empty());
    }

    // 6. Mixed posedge/negedge edges and multiple clocks in always_ff and concurrent assertions
    CHECK_THROWS_AS(convertInline(R"(
        module mixed_clk_edges (input logic clk, input logic d, output logic q1, output logic q2);
          always_ff @(posedge clk) q1 <= d;
          always_ff @(negedge clk) q2 <= d;
        endmodule
    )"),
                    ConvertError);
    CHECK_THROWS_AS(convertInline(R"(
        module dual_clk (input logic clk1, input logic clk2, input logic d, output logic q1, output logic q2);
          always_ff @(posedge clk1) q1 <= d;
          always_ff @(posedge clk2) q2 <= d;
        endmodule
    )"),
                    ConvertError);
    CHECK_THROWS_AS(convertInline(R"(
        module sva_mixed_clk (input logic clk, input logic d, output logic q);
          always_ff @(posedge clk) q <= d;
          p_neg: assert property (@(negedge clk) q == d);
        endmodule
    )"),
                    ConvertError);
    CHECK_THROWS_AS(convertInline(R"(
        module sva_dual_clk (input logic clk1, input logic clk2, input logic d, output logic q);
          always_ff @(posedge clk1) q <= d;
          p_other: assert property (@(posedge clk2) q == d);
        endmodule
    )"),
                    ConvertError);

    // 7. Multiple sequential / combinational drivers (§2.4)
    CHECK_THROWS_AS(convertInline(R"(
        module multi_ff (input logic clk, input logic d, input logic e, output logic q);
          always_ff @(posedge clk) q <= d;
          always_ff @(posedge clk) q <= e;
        endmodule
    )"),
                    ConvertError);
    CHECK_THROWS_AS(convertInline(R"(
        module multi_comb (input logic a, input logic b, output logic y);
          always_comb y = a;
          always_comb y = b;
        endmodule
    )"),
                    ConvertError);

    // 8. Combinational loop and incomplete partial-bit self-loop in always_comb (§2.4)
    CHECK_THROWS_AS(convertInline(R"(
        module comb_loop (output logic a, output logic b);
          assign a = ~b;
          assign b = a;
        endmodule
    )"),
                    ConvertError);
    CHECK_THROWS_AS(convertInline(R"(
        module partial_latch_loop (input logic [3:0] x, output logic [3:0] y);
          always_comb begin
            // Bit 3 is never assigned -> combinational self-loop / inferred latch!
            y[0] = x[0];
            y[1] = x[1];
            y[2] = x[2];
          end
        endmodule
    )"),
                    ConvertError);

    // 9. Combinational loop multiplied by 0 is STILL caught before IR simplification!
    CHECK_THROWS_AS(convertInline(R"(
        module zero_masked_loop (output logic [3:0] a, output logic [3:0] b);
          assign a = b * 4'd0;
          assign b = a;
        endmodule
    )"),
                    ConvertError);
}

TEST_CASE("convert stress: hierarchical soundness rejections, slice overlap vs disjoint, and loop caps",
          "[convert][soundness][stress]") {
    // 1. Dual clock hidden inside a child instance.
    CHECK_THROWS_AS(convertInline(R"(
        module child_clk2 (input logic c, input logic d, output logic q);
          always_ff @(posedge c) q <= d;
        endmodule
        module top_dual_hier (input logic clk1, input logic clk2, input logic d,
                              output logic q1, output logic q2);
          always_ff @(posedge clk1) q1 <= d;
          child_clk2 u_sub (.c(clk2), .d(d), .q(q2));
        endmodule
    )"),
                    ConvertError);

    // 2. Mixed negedge clock hidden inside a child instance while top uses posedge.
    CHECK_THROWS_AS(convertInline(R"(
        module child_neg (input logic c, input logic d, output logic q);
          always_ff @(negedge c) q <= d;
        endmodule
        module top_neg_hier (input logic clk, input logic d, output logic q1, output logic q2);
          always_ff @(posedge clk) q1 <= d;
          child_neg u_sub (.c(clk), .d(d), .q(q2));
        endmodule
    )"),
                    ConvertError);

    // 3. always_latch hidden inside a generate block.
    CHECK_THROWS_AS(convertInline(R"(
        module gen_latch (input logic en, input logic d, output logic q);
          generate
            if (1) begin : g_bad
              always_latch if (en) q = d;
            end
          endgenerate
        endmodule
    )"),
                    ConvertError);

    // 4. Intra-assignment delay hidden inside nested branch in always_ff emits a warning.
    {
        auto tsNestedDly = convertInline(R"(
            module nested_delay (input logic clk, input logic en, input logic d, output logic q);
              always_ff @(posedge clk) begin
                if (en) q <= #1 d;
              end
            endmodule
        )");
        CHECK_FALSE(tsNestedDly.warnings.empty());
    }

    // 5. Overlapping packed slice continuous drivers rejected; disjoint slices succeed!
    CHECK_THROWS_AS(convertInline(R"(
        module overlap_slices (input logic [2:0] a, input logic [2:0] b, output logic [3:0] y);
          assign y[3:1] = a;
          assign y[2:0] = b;
        endmodule
    )"),
                    ConvertError);
    auto tsDisjoint = convertInline(R"(
        module disjoint_slices (input logic [3:0] hi, input logic [3:0] lo, output logic [7:0] y);
          assign y[7:4] = hi;
          assign y[3:0] = lo;
        endmodule
    )");
    REQUIRE(tsDisjoint.find("y").has_value());
    CHECK(tsDisjoint.signals[*tsDisjoint.find("y")].kind == SignalKind::Wire);

    // 6. Deep 10-distinct-wire combinational cycle caught by IrValidator.
    CHECK_THROWS_AS(convertInline(R"(
        module deep_comb_cycle (output logic w0, output logic w9);
          logic w1, w2, w3, w4, w5, w6, w7, w8;
          assign w0 = ~w9;
          assign w1 = w0;
          assign w2 = w1;
          assign w3 = w2;
          assign w4 = w3;
          assign w5 = w4;
          assign w6 = w5;
          assign w7 = w6;
          assign w8 = w7;
          assign w9 = w8;
        endmodule
    )"),
                    ConvertError);

    // 7. Configurable maxLoopIterations enforced on `foreach` and `repeat` loops too.
    const std::string foreachSv = R"(
        module foreach_cap (input logic [3:0] arr [0:9], output logic [7:0] sum);
          always_comb begin
            sum = 8'd0;
            foreach (arr[i])
              sum = sum + {4'd0, arr[i]};
          end
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(foreachSv, {}, {.maxLoopIterations = 6}), ConvertError);
    CHECK(convertInline(foreachSv, {}, {.maxLoopIterations = 10}).find("sum").has_value());

    const std::string repeatSv = R"(
        module repeat_cap (input logic [7:0] x, output logic [7:0] y);
          always_comb begin
            y = 8'd0;
            repeat (9) y = y + x;
          end
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(repeatSv, {}, {.maxLoopIterations = 8}), ConvertError);
    CHECK(convertInline(repeatSv, {}, {.maxLoopIterations = 9}).find("y").has_value());
}

TEST_CASE("convert validates single global clock and rejects unsupported timing controls",
          "[convert][clock][error]") {
    // 1. Multiple clocks across always_ff blocks.
    const std::string twoClks = R"(
        module two_clks (
            input  logic clk1,
            input  logic clk2,
            input  logic d,
            output logic q1,
            output logic q2
        );
          always_ff @(posedge clk1) q1 <= d;
          always_ff @(posedge clk2) q2 <= d;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(twoClks), ConvertError);

    // 2. Assertion clock mismatching sequential clock.
    const std::string assertClkMismatch = R"(
        module assert_clk_mismatch (
            input  logic clk1,
            input  logic clk2,
            input  logic d,
            output logic q
        );
          always_ff @(posedge clk1) q <= d;
          p_bad: assert property (@(posedge clk2) q == q);
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(assertClkMismatch), ConvertError);

    // 3. Mixed posedge and negedge on the same clock.
    const std::string mixedEdge = R"(
        module mixed_edge (
            input  logic clk,
            input  logic d,
            output logic q1,
            output logic q2
        );
          always_ff @(posedge clk) q1 <= d;
          always_ff @(negedge clk) q2 <= d;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(mixedEdge), ConvertError);

    // 4. Event-driven / derived combinational clock @(posedge comp_out).
    const std::string derivedCombClk = R"(
        module derived_comb_clk (
            input  real  vin,
            output logic comp_out,
            output logic [3:0] cnt
        );
          assign comp_out = (vin > 1.0);
          always @(posedge comp_out) cnt <= cnt + 4'd1;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(derivedCombClk), ConvertError);

    // 5. Derived sequential (divided) clock.
    const std::string derivedSeqClk = R"(
        module derived_seq_clk (
            input  logic clk,
            output logic clk_div,
            output logic q
        );
          always_ff @(posedge clk) clk_div <= ~clk_div;
          always_ff @(posedge clk_div) q <= ~q;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(derivedSeqClk), ConvertError);

    // 6. Level-sensitive event control @(vin) with an incomplete list.
    const std::string levelEvent = R"(
        module level_ev (
            input  real vin, offset,
            output real vout
        );
          always @(vin) vout = vin + offset;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(levelEvent), ConvertError);

    // 7. Delay-triggered always #10.
    const std::string delayAlways = R"(
        module delay_always (
            output logic osc
        );
          always #10 osc = ~osc;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(delayAlways), ConvertError);

    // 8. Intra-procedural delay #5 inside clocked always block (and initial block).
    const std::string intraProcDelay = R"(
        module intra_delay (
            input  logic clk,
            input  logic a,
            output logic y
        );
          always @(posedge clk) begin
            #5 y <= a;
          end
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(intraProcDelay), ConvertError);

    // 9. always_latch rejected.
    const std::string latchSv = R"(
        module latch_m (
            input  logic en,
            input  logic d,
            output logic q
        );
          always_latch begin
            if (en) q <= d;
          end
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(latchSv), ConvertError);

    // 10. Multi-event sensitivity list without matching async reset branch.
    const std::string badMultiEv = R"(
        module bad_multi_ev (
            input  logic clk1,
            input  logic clk2,
            input  logic d,
            output logic q
        );
          always_ff @(posedge clk1 or posedge clk2) q <= d;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(badMultiEv), ConvertError);

    // 11. Reversed async reset order @(negedge rst_n or posedge clk) and `rst_n == 1'b0` succeed.
    const std::string revReset = R"(
        module rev_reset (
            input  logic clk,
            input  logic rst_n,
            input  logic d,
            output logic q
        );
          always_ff @(negedge rst_n or posedge clk) begin
            if (rst_n == 1'b0)
              q <= 1'b0;
            else
              q <= d;
          end
          p_ok: assert property (@(posedge clk) q == q);
        endmodule
    )";
    auto tsRev = convertInline(revReset);
    auto idQ = tsRev.find("q");
    REQUIRE(idQ.has_value());
    CHECK(regStorage(tsRev, "q").kind == SignalKind::State);
    REQUIRE(regStorage(tsRev, "q").init != nullptr);
    CHECK(regStorage(tsRev, "q").init->constBool() == false);

    // 12. Ignored continuous/net/intra-assignment delays emit warnings (not silent!).
    const std::string delayWarnSv = R"(
        module delay_warn (
            input  logic clk,
            input  logic a,
            output logic y,
            output logic q
        );
          wire #2 w = a;
          assign #5 y = w;
          always_ff @(posedge clk) q <= #1 a;
        endmodule
    )";
    auto tsWarn = convertInline(delayWarnSv);
    CHECK(tsWarn.warnings.size() == 3);
}

TEST_CASE("convert reports inferred latches separately from combinational loops",
          "[convert][latch][error]") {
    auto err = [](const std::string& body) {
        return "module m (input logic en, input logic [1:0] s, input logic [1:0] a, "
               "output logic [1:0] y); " + body + " endmodule";
    };
    const std::vector<std::string> latches = {
        "always_comb if (en) y = a;",
        "always @* begin case (s) 2'd0: y = a; 2'd1: y = ~a; endcase end",
        "always_comb begin if (en) begin if (s[0]) y = a; end else y = 2'd0; end",
        "always_comb y[0] = a[0];",
    };
    for (const auto& l : latches) {
        INFO(l);
        CHECK_THROWS_WITH(convertInline(err(l)), ContainsSubstring("latch inferred for 'y'"));
    }
    // Genuine feedback keeps the loop message.
    CHECK_THROWS_WITH(convertInline(err("always_comb y = ~y;")),
                      ContainsSubstring("combinational loop"));
    // Assigned on every path, via default-first or per-bit writes.
    CHECK_NOTHROW(convertInline(err("always_comb begin y = 2'd0; if (en) y = a; end")));
    CHECK_NOTHROW(convertInline(err("always_comb begin y[0] = a[1]; y[1] = a[0]; end")));
}

TEST_CASE("convert rejects combinational and cyclic-init loops, allows acyclic bit-slice chains",
          "[convert][loop][error]") {
    const std::string selfLoop = R"(
        module osc_m (output logic osc);
          assign osc = ~osc;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(selfLoop), ConvertError);

    const std::string delayedOsc = R"(
        module delay_osc_m (output logic osc);
          assign #5 osc = ~osc;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(delayedOsc), ConvertError);

    const std::string mutualLoop = R"(
        module mutual_loop (output logic a, output logic b);
          assign a = b;
          assign b = ~a;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(mutualLoop), ConvertError);

    const std::string combSelfLoop = R"(
        module comb_self (output logic a);
          always_comb a = ~a;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(combSelfLoop), ConvertError);

    const std::string realSelfLoop = R"(
        module real_loop (output real x);
          assign x = x + 1.0;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(realSelfLoop), ConvertError);

    const std::string bitSliceLoop = R"(
        module slice_loop (output logic [1:0] c);
          assign c[0] = c[1];
          assign c[1] = ~c[0];
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(bitSliceLoop), ConvertError);

    // Acyclic ripple-carry bit-slice chain is valid combinational logic.
    const std::string acyclicSlices = R"(
        module acyclic_slices (input logic cin, output logic [2:0] c);
          assign c[0] = cin;
          assign c[1] = c[0];
          assign c[2] = c[1];
        endmodule
    )";
    auto tsOk = convertInline(acyclicSlices);
    REQUIRE(tsOk.find("c").has_value());
    CHECK(tsOk.signals[*tsOk.find("c")].kind == SignalKind::Wire);
}

TEST_CASE("a repeated sequence is refused where its repetition could not be honoured",
          "[convert][sva][soundness][error]") {
    // `a` holds for two cycles only, so none of these may be reduced to a plain `a`.
    const auto withProperty = [](const std::string& property) {
        return "module m (input logic clk, input logic a, b, s);\n"
               "  assert property (@(posedge clk) " +
               property + ");\nendmodule\n";
    };
    for (const auto* property :
         {"s |-> (a[*3] and b)", "s |-> not (a[*3])", "s |-> (a[*3] or a[*4])"}) {
        INFO(property);
        CHECK_THROWS_WITH(convertInline(withProperty(property)),
                          ContainsSubstring("a repeated sequence is not supported"));
    }
    CHECK_NOTHROW(convertInline(withProperty("s |-> a[*3]")));
}
