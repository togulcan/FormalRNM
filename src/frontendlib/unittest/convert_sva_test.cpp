// SPDX-License-Identifier: MIT
// Unit tests for the conversion of SystemVerilog to the IR: assertions, covers, and assumptions.

#include "convert.hpp"
#include "frontend_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace formalrnm;
using namespace formalrnm::ir;
using namespace formalrnm::test;

TEST_CASE("convert extracts concurrent properties with disable iff, |->, and |=>", "[convert]") {
    const std::string sv = R"(
        module conc_props (
            input logic clk,
            input logic rst_n,
            input logic a,
            input logic b
        );
          p_overlapped: assert property (@(posedge clk) disable iff (!rst_n) a |-> b);
          p_next_cycle: assert property (@(posedge clk) disable iff (!rst_n) a |=> b);
        endmodule
    )";

    auto ts = convertInline(sv);
    auto* pOver = findProperty(ts, "p_overlapped");
    auto* pNext = findProperty(ts, "p_next_cycle");
    REQUIRE(pOver != nullptr);
    REQUIRE(pNext != nullptr);
    CHECK(pOver->concurrent);
    CHECK(pNext->concurrent);

    // Non-overlapped implication `|=>` requires a synthesized monitor state signal.
    bool hasMonitor = false;
    for (const auto& sig : ts.signals) {
        if (sig.isMonitor && sig.kind == SignalKind::State)
            hasMonitor = true;
    }
    CHECK(hasMonitor);
}

TEST_CASE("convert supports $past() in concurrent properties", "[convert]") {
    const std::string sv = R"(
        module past_m (
            input logic clk,
            input logic rst_n,
            input real  vin
        );
          p_slew: assert property (@(posedge clk) disable iff (!rst_n)
              (vin - $past(vin) <= 0.5));
        endmodule
    )";

    auto ts = convertInline(sv);
    REQUIRE(findProperty(ts, "p_slew") != nullptr);
    bool hasRealMonitor = false;
    for (const auto& sig : ts.signals) {
        if (sig.isMonitor && sig.kind == SignalKind::State && sig.sort.isReal())
            hasRealMonitor = true;
    }
    CHECK(hasRealMonitor);
}

TEST_CASE("convert handles immediate cover, concurrent cover property, and antecedents",
          "[convert]") {
    const std::string sv = R"(
        module cover_m (
            input logic clk,
            input logic rst_n,
            input logic a,
            input logic b,
            input real  vin
        );
          always_comb begin
            c_imm: cover (vin > 1.5);
          end

          c_conc: cover property (@(posedge clk) disable iff (!rst_n) (vin < 0.5));
          c_imp:  cover property (@(posedge clk) disable iff (!rst_n) a |-> b);
          p_imp:  assert property (@(posedge clk) disable iff (!rst_n) a |-> b);
          c_next: cover property (@(posedge clk) disable iff (!rst_n) a |=> b);
        endmodule
    )";

    auto ts = convertInline(sv);
    CHECK(ts.covers().size() == 4);
    CHECK(ts.asserts().size() == 1);

    auto* cImm = findProperty(ts, "c_imm");
    auto* cConc = findProperty(ts, "c_conc");
    auto* cImp = findProperty(ts, "c_imp");
    auto* pImp = findProperty(ts, "p_imp");
    auto* cNext = findProperty(ts, "c_next");
    REQUIRE(cImm != nullptr);
    REQUIRE(cConc != nullptr);
    REQUIRE(cImp != nullptr);
    REQUIRE(pImp != nullptr);
    REQUIRE(cNext != nullptr);

    CHECK(cImm->kind == Property::Kind::Cover);
    CHECK_FALSE(cImm->concurrent);
    CHECK(cConc->kind == Property::Kind::Cover);
    CHECK(cConc->concurrent);
    CHECK(cImp->antecedent != nullptr);
    CHECK(pImp->antecedent != nullptr);
    CHECK(cNext->kind == Property::Kind::Cover);
}

TEST_CASE("convert handles guarded immediate cover and $past in cover property", "[convert]") {
    const std::string sv = R"(
        module guarded_cover_m (
            input logic clk,
            input logic rst_n,
            input logic en,
            input real  vdd
        );
          always_comb begin
            if (en) begin
              c_guarded: cover (vdd < 1.2);
            end
          end

          c_slew_hit: cover property (@(posedge clk) disable iff (!rst_n)
              (vdd - $past(vdd) >= 0.2));

          p_dis_imp: assert property (@(posedge clk) disable iff (!rst_n)
              en |-> (vdd >= 0.0));
        endmodule
    )";

    auto ts = convertInline(sv);
    auto* cGuard = findProperty(ts, "c_guarded");
    auto* cSlew = findProperty(ts, "c_slew_hit");
    auto* pDisImp = findProperty(ts, "p_dis_imp");
    REQUIRE(cGuard != nullptr);
    REQUIRE(cSlew != nullptr);
    REQUIRE(pDisImp != nullptr);

    CHECK(cGuard->kind == Property::Kind::Cover);
    CHECK(cGuard->enable != nullptr);
    CHECK_FALSE(cGuard->enable->constBool().value_or(false));

    CHECK(cSlew->kind == Property::Kind::Cover);
    CHECK(cSlew->enable != nullptr);
    CHECK_FALSE(cSlew->enable->constBool().value_or(false)); // guarded by has_past && rst_n

    CHECK(pDisImp->antecedent != nullptr);
    CHECK(pDisImp->enable != nullptr);

    // Direct AstConverter produces equivalent transition system metadata.
    auto design = elaborateInline(sv);
    auto viaClass = AstConverter(*design).convert();
    CHECK(viaClass.covers().size() == ts.covers().size());
    CHECK(viaClass.asserts().size() == ts.asserts().size());
}

TEST_CASE("convert handles SVA $rose, $fell, $stable, and $changed", "[convert][sva]") {
    const std::string sv = R"(
        module edge_sva_m (
            input logic clk,
            input logic en,
            input logic [3:0] code,
            input real  vin
        );
          a_rose:    assert property (@(posedge clk) $rose(en) |-> (vin >= 0.0));
          a_fell:    assert property (@(posedge clk) $fell(en) |-> (code == 4'd0));
          a_stable:  assert property (@(posedge clk) $stable(vin) |-> $stable(en));
          c_changed: cover  property (@(posedge clk) $changed(code));
        endmodule
    )";

    auto ts = convertInline(sv);
    CHECK(ts.properties.size() == 4);
    size_t pastMons = 0;
    size_t hasPastMons = 0;
    for (const auto& s : ts.signals) {
        if (s.isMonitor && s.name.find("__mon_past_") == 0)
            ++pastMons;
        if (s.isMonitor && s.name.find("__mon_has_past_") == 0)
            ++hasPastMons;
    }
    CHECK(pastMons >= 5);
    CHECK(hasPastMons >= 4);
}

TEST_CASE("convert handles SVA multi-cycle sequence delays ##N and ##[m:n]", "[convert][sva]") {
    const std::string sv = R"(
        module seq_delay_m (
            input logic clk,
            input logic req,
            input logic ack,
            input logic done
        );
          a_fixed:  assert property (@(posedge clk) req |-> ##2 ack);
          a_chain:  assert property (@(posedge clk) req |-> ack ##1 done);
          a_window: assert property (@(posedge clk) req |-> ##[1:3] ack);
          a_nonov:  assert property (@(posedge clk) req |=> ##1 ack);
          a_ant:    assert property (@(posedge clk) (req ##2 ack) |-> done);
          c_seq:    cover  property (@(posedge clk) req ##[1:2] ack ##1 done);
        endmodule
    )";

    auto ts = convertInline(sv);
    CHECK(ts.properties.size() == 6);
    CHECK(ts.asserts().size() == 5);
    CHECK(ts.covers().size() == 1);

    size_t seqMons = 0;
    size_t winMons = 0;
    for (const auto& s : ts.signals) {
        if (s.isMonitor && s.name.find("__mon_seq_") == 0)
            ++seqMons;
        if (s.isMonitor && s.name.find("__mon_win_") == 0)
            ++winMons;
    }
    CHECK(seqMons >= 4);
    CHECK(winMons == 3);
}

TEST_CASE("convert rejects unbounded SVA sequence delay", "[convert][sva][error]") {
    const std::string sv = R"(
        module bad_seq_m (
            input logic clk,
            input logic req,
            input logic ack
        );
          a_unbounded: assert property (@(posedge clk) req |-> ##[1:$] ack);
        endmodule
    )";

    CHECK_THROWS_AS(convertInline(sv), ConvertError);
}

TEST_CASE("convert avoids duplicate has_past monitors and handles standalone assert sequences",
          "[convert][sva]") {
    const std::string sv = R"(
        module standalone_seq_m (
            input logic clk,
            input logic a,
            input logic b
        );
          a_standalone: assert property (@(posedge clk) a ##1 b);
          a_delay_only: assert property (@(posedge clk) ##2 b);
          c_rose_seq:   cover  property (@(posedge clk) $rose(a) ##1 b);
        endmodule
    )";

    auto ts = convertInline(sv);
    REQUIRE(ts.properties.size() == 3);
    // Standalone `a ##1 b` must NOT collapse to `seq_mon && b` (which would fail at cycle 0);
    // `a_delay_only` must gate its enable on a 2-cycle delay monitor.
    CHECK(ts.properties[1].enable != nullptr);
    CHECK(ts.properties[1].enable->op != Op::ConstBV);

    // `$rose(a) ##1 b` should synthesize exactly 1 `has_past` monitor (not duplicated).
    size_t hasPastCount = 0;
    for (const auto& s : ts.signals) {
        if (s.isMonitor && s.name.find("__mon_has_past_") == 0)
            ++hasPastCount;
    }
    CHECK(hasPastCount == 1);
}

TEST_CASE("convert synthesizes N-stage has_past chain for multi-tick $past(x, N)",
          "[convert][sva][past]") {
    const std::string sv = R"(
        module past3_m (
            input logic clk,
            input logic rst_n,
            input real  x
        );
          p_past3: assert property (@(posedge clk) disable iff (!rst_n)
              x == $past(x, 3));
        endmodule
    )";

    auto ts = convertInline(sv);
    REQUIRE(ts.properties.size() == 1);
    size_t hasPastCount = 0;
    size_t pastDelayCount = 0;
    for (const auto& s : ts.signals) {
        if (s.isMonitor && s.name.find("__mon_has_past_") == 0)
            ++hasPastCount;
        if (s.isMonitor && s.name.find("__mon_past_") == 0)
            ++pastDelayCount;
    }
    CHECK(hasPastCount == 3);
    CHECK(pastDelayCount == 3);

    const std::string badPastZero = R"(
        module past0_m (
            input logic clk,
            input real  x
        );
          p_bad: assert property (@(posedge clk) x == $past(x, 0));
        endmodule
    )";
    TempSvFile badPastFile(badPastZero);
    auto badRes = elaborate({.files = {badPastFile.str()}});
    CHECK_FALSE(badRes.ok());
}

TEST_CASE("convert $past history guard ignores disable iff", "[convert][sva][reset]") {
    auto ts = convertInline(R"(
        module mid_reset_past (input logic clk, input logic rst_n, input logic a, input logic b,
                               input logic en);
          p_rose_guard: assert property (@(posedge clk) disable iff (!rst_n) $rose(a) |-> b);
          p_gated: assert property (@(posedge clk) disable iff (!rst_n) $past(a, 1, en) |-> b);
        endmodule
    )");

    const auto idRst = ts.find("rst_n");
    REQUIRE(idRst.has_value());
    size_t guards = 0;
    for (const auto& s : ts.signals) {
        if (!s.isMonitor || s.name.find("__mon_has_past") != 0)
            continue;
        ++guards;
        INFO(s.name);
        REQUIRE(s.init != nullptr);
        CHECK(s.init->constBool() == false);
        REQUIRE(s.next != nullptr);
        // Only elapsed ticks matter: IEEE 1800 samples `$past` even while disabled.
        CHECK_FALSE(exprUsesVar(s.next, *idRst));
    }
    CHECK(guards >= 2);
}

TEST_CASE("convert lowers restrict property to Assume, handles gated $past, and rejects multiple drivers",
          "[convert][sva][drivers][error]") {
    // 1. restrict property -> Assume.
    const std::string restrictSv = R"(
        module restrict_m (input logic clk, input real vin);
          r_range: restrict property (@(posedge clk) vin >= 0.0 && vin <= 3.3);
          p_check: assert property (@(posedge clk) vin >= 0.0);
        endmodule
    )";
    auto tsR = convertInline(restrictSv);
    REQUIRE(tsR.assumes().size() == 1);
    CHECK(tsR.assumes()[0]->name == "r_range");
    REQUIRE(tsR.asserts().size() == 1);

    // 2. Gated $past(x, n, gating) synthesizes gated history monitor & validates clocking arg.
    const std::string gatedPastSv = R"(
        module gated_past_m (input logic clk, input logic en, input real x);
          p_gp: assert property (@(posedge clk) $past(x, 2, en) >= 0.0);
        endmodule
    )";
    auto tsG = convertInline(gatedPastSv);
    size_t gatedHasPast = 0;
    for (const auto& s : tsG.signals) {
        if (s.isMonitor && s.name.find("__mon_has_past_g_") == 0)
            ++gatedHasPast;
    }
    CHECK(gatedHasPast == 2);

    const std::string badPastClk = R"(
        module bad_past_clk (input logic clk1, input logic clk2, input logic en, input real x);
          p_bad: assert property (@(posedge clk1) $past(x, 1, en, @(posedge clk2)) >= 0.0);
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(badPastClk), ConvertError);

    // 3. Multiple procedural/continuous/overlapping-slice/initial drivers rejected.
    const std::string multiComb = R"(
        module multi_comb (input logic a, input logic b, output logic y);
          always @* y = a;
          always @* y = b;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(multiComb), ConvertError);

    const std::string multiSeq = R"(
        module multi_seq (input logic clk, input logic a, input logic b, output logic q);
          always @(posedge clk) q <= a;
          always @(posedge clk) q <= b;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(multiSeq), ConvertError);

    const std::string combAndSeq = R"(
        module comb_and_seq (input logic clk, input logic a, output logic x);
          always @* x = a;
          always @(posedge clk) x <= ~a;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(combAndSeq), ConvertError);

    const std::string multiAssignVar = R"(
        module multi_assign_var (input logic a, input logic b, output logic x);
          assign x = a;
          assign x = b;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(multiAssignVar), ConvertError);

    const std::string overlapSlice = R"(
        module overlap_slice (input logic [1:0] a, input logic [1:0] b, output logic [2:0] y);
          assign y[2:1] = a;
          assign y[1:0] = b;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(overlapSlice), ConvertError);

    const std::string multiInit = R"(
        module multi_init (output logic x);
          initial x = 1'b0;
          initial x = 1'b1;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(multiInit), ConvertError);
}
