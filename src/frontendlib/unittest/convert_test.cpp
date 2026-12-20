// SPDX-License-Identifier: MIT
// Unit tests for slang AST -> formalrnm::ir::TransitionSystem conversion.

#include "convert.hpp"
#include "frontend_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace formalrnm;
using namespace formalrnm::ir;
using namespace formalrnm::test;

TEST_CASE("convert maps top-level ports and sorts accurately", "[convert]") {
    const std::string sv = R"(
        module ports_m (
            input  logic              clk,
            input  logic [7:0]        u8_in,
            input  logic signed [7:0] s8_in,
            input  real               vin,
            output real               vout,
            output logic              flag
        );
          assign vout = vin + 1.0;
          assign flag = (u8_in == 8'd0) && (s8_in < 0);
        endmodule
    )";

    auto ts = convertInline(sv);
    CHECK(ts.top == "ports_m");

    auto idU8 = ts.find("u8_in");
    auto idS8 = ts.find("s8_in");
    auto idVin = ts.find("vin");
    auto idVout = ts.find("vout");
    auto idFlag = ts.find("flag");

    REQUIRE(idU8.has_value());
    REQUIRE(idS8.has_value());
    REQUIRE(idVin.has_value());
    REQUIRE(idVout.has_value());
    REQUIRE(idFlag.has_value());

    CHECK(ts.signals[*idU8].kind == SignalKind::Input);
    CHECK(ts.signals[*idU8].sort == Sort::bv(8, false));
    CHECK(ts.signals[*idU8].isTopPort);

    CHECK(ts.signals[*idS8].kind == SignalKind::Input);
    CHECK(ts.signals[*idS8].sort == Sort::bv(8, true));

    CHECK(ts.signals[*idVin].kind == SignalKind::Input);
    CHECK(ts.signals[*idVin].sort.isReal());

    CHECK(ts.signals[*idVout].kind == SignalKind::Wire);
    CHECK(ts.signals[*idVout].sort.isReal());
    CHECK(ts.signals[*idVout].def != nullptr);

    CHECK(ts.signals[*idFlag].kind == SignalKind::Wire);
    CHECK(ts.signals[*idFlag].sort == Sort::boolean());
    CHECK(ts.signals[*idFlag].def != nullptr);
}

TEST_CASE("convert handles always_comb with if/else, case, and blocking SSA", "[convert]") {
    const std::string sv = R"(
        module comb_m (
            input  logic [1:0] sel,
            input  real        a,
            input  real        b,
            output real        y
        );
          real tmp;
          always_comb begin
            tmp = a;
            case (sel)
              2'd0: tmp = a + b;
              2'd1: tmp = a - b;
              2'd2: tmp = tmp * 2.0;
              default: tmp = 0.0;
            endcase
            if (sel == 2'd3)
              y = -a;
            else
              y = tmp;
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    auto idY = ts.find("y");
    REQUIRE(idY.has_value());
    CHECK(ts.signals[*idY].kind == SignalKind::Wire);
    CHECK(ts.signals[*idY].sort.isReal());
    CHECK(ts.signals[*idY].def != nullptr);
}

TEST_CASE("convert handles always_ff state registers with reset and hold", "[convert]") {
    const std::string sv = R"(
        module seq_m (
            input  logic       clk,
            input  logic       rst_n,
            input  logic       en,
            input  real        din,
            output logic [3:0] cnt,
            output real        v_hold
        );
          always_ff @(posedge clk or negedge rst_n) begin
            if (!rst_n) begin
              cnt    <= 4'd3;
              v_hold <= 1.25;
            end else if (en) begin
              cnt    <= cnt + 4'd1;
              v_hold <= din;
            end
          end
        endmodule
    )";

    // With autoAsyncReset disabled, registers start unconstrained (init == nullptr).
    auto tsNoRst = convertInline(sv, {}, {.autoAsyncReset = false});
    auto idCntNoRst = tsNoRst.find("cnt");
    auto idVholdNoRst = tsNoRst.find("v_hold");
    REQUIRE(idCntNoRst.has_value());
    REQUIRE(idVholdNoRst.has_value());
    CHECK(tsNoRst.signals[*idCntNoRst].kind == SignalKind::State);
    CHECK(tsNoRst.signals[*idCntNoRst].init == nullptr);
    CHECK(tsNoRst.signals[*idCntNoRst].next != nullptr);
    CHECK(tsNoRst.signals[*idVholdNoRst].kind == SignalKind::State);
    CHECK(tsNoRst.signals[*idVholdNoRst].init == nullptr);
    CHECK(tsNoRst.signals[*idVholdNoRst].next != nullptr);

    // By default, structural async reset `@(posedge clk or negedge rst_n)` populates State::init.
    auto ts = convertInline(sv);
    auto idCnt = ts.find("cnt");
    auto idVhold = ts.find("v_hold");
    REQUIRE(idCnt.has_value());
    REQUIRE(idVhold.has_value());

    CHECK(ts.signals[*idCnt].kind == SignalKind::State);
    CHECK(ts.signals[*idCnt].sort == Sort::bv(4));
    CHECK(ts.signals[*idCnt].init != nullptr);
    CHECK(ts.signals[*idCnt].next != nullptr);

    CHECK(ts.signals[*idVhold].kind == SignalKind::State);
    CHECK(ts.signals[*idVhold].sort.isReal());
    CHECK(ts.signals[*idVhold].init != nullptr);
    CHECK(ts.signals[*idVhold].next != nullptr);
}

TEST_CASE("convert handles bit-selects, part-selects, concat, and replication", "[convert]") {
    const std::string sv = R"(
        module bits_m (
            input  logic [7:0] x,
            output logic [7:0] swapped,
            output logic [3:0] rep,
            output logic       msb
        );
          assign swapped = {x[3:0], x[7:4]};
          assign rep     = {2{x[1:0]}};
          assign msb     = x[7];
        endmodule
    )";

    auto ts = convertInline(sv);
    for (const char* name : {"swapped", "rep", "msb"}) {
        auto id = ts.find(name);
        REQUIRE(id.has_value());
        CHECK(ts.signals[*id].kind == SignalKind::Wire);
        CHECK(ts.signals[*id].def != nullptr);
    }
}

TEST_CASE("convert handles mixed-signal domain bridges ($itor and $rtoi)", "[convert]") {
    const std::string sv = R"(
        module bridge_m (
            input  logic [3:0] code,
            input  real        vin,
            output real        vout,
            output logic [7:0] quant
        );
          always_comb begin
            vout  = $itor(code) * 0.25;
            quant = 8'($rtoi(vin * 10.0));
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    auto idVout = ts.find("vout");
    auto idQuant = ts.find("quant");
    REQUIRE(idVout.has_value());
    REQUIRE(idQuant.has_value());
    CHECK(ts.signals[*idVout].sort.isReal());
    CHECK(ts.signals[*idQuant].sort == Sort::bv(8));
}

TEST_CASE("convert extracts immediate assume/assert with path conditions", "[convert]") {
    const std::string sv = R"(
        module imm_props (
            input logic en,
            input real  vin
        );
          always_comb begin
            assume (vin >= 0.0);
            if (en) begin
              assume (vin <= 3.3);
              assert (vin >= 0.0);
            end
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    CHECK(ts.assumes().size() == 2);
    CHECK(ts.asserts().size() == 1);
    // The guarded assert must carry an enable condition that is not trivially constant true.
    CHECK(ts.asserts()[0]->enable != nullptr);
    CHECK_FALSE(ts.asserts()[0]->enable->constBool().value_or(false));
}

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

TEST_CASE("convert flattens module hierarchy and parameterized instances", "[convert]") {
    auto res = elaborate({.files = {FORMALRNM_EXAMPLES_DIR "/hierarchical_pmic.sv"}});
    REQUIRE(res.ok());

    auto ts = convert(*res.design);
    CHECK(ts.top == "hierarchical_pmic");
    CHECK(ts.find("vcore").has_value());
    CHECK(ts.find("vio").has_value());
    CHECK(ts.find("alert").has_value());
    CHECK(findProperty(ts, "p_both_ok_clears_alert") != nullptr);
    CHECK(findProperty(ts, "p_vcore_never_trips_above_0v8") != nullptr);
}

TEST_CASE("convert handles generate-if and generate-for blocks", "[convert]") {
    const std::string sv = R"(
        module gen_m #(parameter bit USE_OFFSET = 1) (
            input  real vin,
            output real vout
        );
          generate
            if (USE_OFFSET) begin : g_off
              assign vout = vin + 0.1;
            end else begin : g_no_off
              assign vout = vin;
            end
          endgenerate
        endmodule
    )";

    auto ts = convertInline(sv);
    auto idVout = ts.find("vout");
    REQUIRE(idVout.has_value());
    CHECK(ts.signals[*idVout].def != nullptr);
}

TEST_CASE("convert throws ConvertError on unsupported constructs", "[convert]") {
    const std::string sv = R"(
        module unsup_m (
            input  logic       clk,
            input  logic [3:0] n,
            output logic [3:0] acc
        );
          always_comb begin
            int i = 0;
            acc = 4'd0;
            while (i < n) begin
              acc = acc + 4'd1;
              i = i + 1;
            end
          end
        endmodule
    )";

    auto design = elaborateInline(sv);
    CHECK_THROWS_AS(convert(*design), ConvertError);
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

TEST_CASE("convert handles compound assignments, always @*, initial, and enums", "[convert]") {
    const std::string sv = R"(
        module misc_sv_m (
            input  logic       clk,
            input  logic       step,
            output logic [3:0] cnt,
            output logic       is_done,
            output real        acc
        );
          typedef enum logic [1:0] { IDLE = 2'd0, RUN = 2'd1, DONE = 2'd2 } state_t;
          state_t st;

          initial begin
            st  = IDLE;
            cnt = 4'd0;
            acc = 0.5;
          end

          always @* begin
            is_done = (st == DONE);
          end

          always_ff @(posedge clk) begin
            if (step) begin
              logic [3:0] next_cnt = cnt;
              real        next_acc = acc;
              next_cnt += 4'd1;
              next_acc -= 0.1;
              cnt <= next_cnt;
              acc <= next_acc;
              if (cnt == 4'd3)
                st <= DONE;
              else
                st <= RUN;
            end
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    auto idCnt = ts.find("cnt");
    auto idAcc = ts.find("acc");
    auto idDone = ts.find("is_done");
    REQUIRE(idCnt.has_value());
    REQUIRE(idAcc.has_value());
    REQUIRE(idDone.has_value());

    CHECK(ts.signals[*idCnt].kind == SignalKind::State);
    CHECK(ts.signals[*idCnt].init != nullptr);
    CHECK(ts.signals[*idCnt].next != nullptr);
    CHECK(ts.signals[*idAcc].kind == SignalKind::State);
    CHECK(ts.signals[*idAcc].sort.isReal());
    CHECK(ts.signals[*idAcc].init != nullptr);
    CHECK(ts.signals[*idAcc].next != nullptr);
    CHECK(ts.signals[*idDone].kind == SignalKind::Wire);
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

TEST_CASE("convert unrolls static for loops, inc/dec, and repeat loops", "[convert][loops]") {
    const std::string sv = R"(
        module loops_m (
            input  logic [3:0] in_bits,
            input  real        ch [0:3],
            output logic [3:0] rev_bits,
            output real        sum_out,
            output logic [3:0] rep_cnt
        );
          always_comb begin
            sum_out = 0.0;
            for (int i = 0; i < 4; i++) begin
              sum_out += ch[i];
            end
            for (int j = 3; j >= 0; j--) begin
              rev_bits[j] = in_bits[3 - j];
            end
            rep_cnt = 4'd0;
            repeat (3) begin
              rep_cnt++;
            end
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    REQUIRE(ts.find("ch[0]").has_value());
    REQUIRE(ts.find("ch[3]").has_value());
    REQUIRE(ts.find("sum_out").has_value());
    REQUIRE(ts.find("rev_bits").has_value());
    REQUIRE(ts.find("rep_cnt").has_value());
    // Loop variables must not leak into transition system signals.
    CHECK_FALSE(ts.find("i").has_value());
    CHECK_FALSE(ts.find("j").has_value());
}

TEST_CASE("convert rejects non-constant and oversized for loops", "[convert][loops][error]") {
    const std::string nonConstSv = R"(
        module bad_loop_dyn (
            input  logic [3:0] n,
            output logic [3:0] acc
        );
          always_comb begin
            acc = 4'd0;
            for (int i = 0; i < n; i++)
              acc += 4'd1;
          end
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(nonConstSv), ConvertError);

    const std::string hugeSv = R"(
        module bad_loop_huge (
            output int acc
        );
          always_comb begin
            acc = 0;
            for (int i = 0; i < 300; i++)
              acc += 1;
          end
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(hugeSv), ConvertError);
}

TEST_CASE("convert inlines user-defined functions with early return and structs",
          "[convert][func]") {
    const std::string sv = R"(
        module func_m (
            input  real x,
            input  real lo,
            input  real hi,
            output real clamped,
            output real abs_x,
            output real scaled_v,
            output real scaled_i
        );
          typedef struct {
            real V;
            real I;
          } ee_net_t;

          function automatic real abs_real(input real a);
            if (a < 0.0)
              return -a;
            return a;
          endfunction

          function automatic real clamp_real(input real v, input real mn, input real mx);
            if (v < mn)
              clamp_real = mn;
            else if (v > mx)
              clamp_real = mx;
            else
              clamp_real = v;
          endfunction

          function automatic ee_net_t scale_net(input ee_net_t n, input real k);
            ee_net_t r;
            r.V = n.V * k;
            r.I = n.I * k;
            return r;
          endfunction

          ee_net_t out_net;
          assign clamped = clamp_real(x, lo, hi);
          assign abs_x   = abs_real(x);
          assign out_net = scale_net('{V: x, I: 0.5}, 2.0);
          assign scaled_v = out_net.V;
          assign scaled_i = out_net.I;
        endmodule
    )";

    auto ts = convertInline(sv);
    REQUIRE(ts.find("clamped").has_value());
    REQUIRE(ts.find("abs_x").has_value());
    REQUIRE(ts.find("out_net.V").has_value());
    REQUIRE(ts.find("out_net.I").has_value());
    REQUIRE(ts.find("scaled_v").has_value());
    REQUIRE(ts.find("scaled_i").has_value());
    CHECK(ts.signals[*ts.find("out_net.V")].sort.isReal());
    CHECK(ts.signals[*ts.find("out_net.I")].sort.isReal());
}

TEST_CASE("convert rejects recursive user-defined function exceeding depth limit",
          "[convert][func][error]") {
    const std::string sv = R"(
        module bad_rec_m (
            input  int x,
            output int y
        );
          function automatic int inf_rec(input int n);
            return inf_rec(n + 1);
          endfunction
          assign y = inf_rec(x);
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(sv), ConvertError);
}

TEST_CASE("convert flattens packed/unpacked structs, unpacked arrays, and ports",
          "[convert][aggregate]") {
    const std::string sv = R"(
        typedef struct {
          real V;
          real I;
        } ee_net_t;

        typedef struct packed {
          logic       ok;
          logic [2:0] code;
        } status_t;

        module buf_sub (
            input  ee_net_t in_n,
            output ee_net_t out_n
        );
          assign out_n = '{V: in_n.V, I: in_n.I * 0.5};
        endmodule

        module agg_top (
            input  ee_net_t  src,
            input  real      arr_desc [3:0],
            output ee_net_t  dst,
            output ee_net_t  bus [0:1],
            output status_t  st,
            output real      first_elem
        );
          buf_sub u_buf (.in_n(src), .out_n(dst));
          assign bus[0] = src;
          assign bus[1] = dst;
          assign first_elem = arr_desc[3];
          always_comb begin
            st = '{ok: 1'b1, code: 3'd5};
            if (dst.V < 1.0)
              st.ok = 1'b0;
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    REQUIRE(ts.find("src.V").has_value());
    REQUIRE(ts.find("src.I").has_value());
    REQUIRE(ts.find("dst.V").has_value());
    REQUIRE(ts.find("dst.I").has_value());
    REQUIRE(ts.find("u_buf.in_n.V").has_value());
    REQUIRE(ts.find("u_buf.out_n.I").has_value());
    REQUIRE(ts.find("bus[0].V").has_value());
    REQUIRE(ts.find("bus[1].I").has_value());
    REQUIRE(ts.find("arr_desc[3]").has_value());
    REQUIRE(ts.find("arr_desc[0]").has_value());
    REQUIRE(ts.find("st").has_value());
    CHECK(ts.signals[*ts.find("st")].sort == Sort::bv(4, false));
    CHECK(ts.signals[*ts.find("src.V")].isTopPort);
    CHECK(ts.signals[*ts.find("dst.I")].kind == SignalKind::Wire);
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

TEST_CASE("convert supports aggregate localparam arrays/structs and rejects packed OOB select",
          "[convert][aggregate]") {
    const std::string sv = R"(
        module param_agg_m (
            input  real x [0:3],
            output real weighted,
            output real nom_v
        );
          typedef struct {
            real V;
            real I;
          } ee_net_t;

          localparam real W [0:3] = '{0.1, 0.2, 0.3, 0.4};
          localparam ee_net_t NOM = '{V: 1.8, I: 0.05};

          ee_net_t out_n;
          assign out_n = NOM;
          assign nom_v = out_n.V;

          always_comb begin
            weighted = 0.0;
            for (int i = 0; i < 4; i++)
              weighted += x[i] * W[i];
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    REQUIRE(ts.find("weighted").has_value());
    REQUIRE(ts.find("nom_v").has_value());
    CHECK(ts.signals[*ts.find("weighted")].kind == SignalKind::Wire);
    CHECK(ts.signals[*ts.find("nom_v")].kind == SignalKind::Wire);

    const std::string oobSv = R"(
        module packed_oob_m (
            input  logic [3:0] v,
            output logic       b
        );
          always_comb begin
            b = 1'b0;
            for (int i = 0; i < 5; i++)
              b = v[i];
          end
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(oobSv), ConvertError);
}

TEST_CASE("convert handles symbolic early return inside for loop in user function",
          "[convert][func][loops]") {
    const std::string sv = R"(
        module fn_loop_ret_m (
            input  real ch [0:3],
            output int  first_hi
        );
          function automatic int find_first(input real a [0:3]);
            for (int i = 0; i < 4; i++) begin
              if (a[i] > 2.0)
                return i;
            end
            return -1;
          endfunction

          assign first_hi = find_first(ch);
        endmodule
    )";

    auto ts = convertInline(sv);
    auto id = ts.find("first_hi");
    REQUIRE(id.has_value());
    CHECK(ts.signals[*id].kind == SignalKind::Wire);
    CHECK(ts.signals[*id].def != nullptr);
}

TEST_CASE("convert resolves multi-driver user-defined nettypes with foreach and .size()",
          "[convert][nettype]") {
    const std::string sv = R"(
        package rnm_udn_pkg;
          typedef struct {
            real V;
            real R;
          } ee_t;

          function automatic real wreal_avg(input real d[]);
            real s = 0.0;
            foreach (d[i])
              s += d[i];
            return s / $itor(d.size());
          endfunction

          function automatic ee_t ee_res(input ee_t d[]);
            real gsum = 0.0;
            real isum = 0.0;
            for (int i = 0; i < d.size(); i++) begin
              if (d[i].R > 0.0) begin
                real g = 1.0 / d[i].R;
                gsum += g;
                isum += d[i].V * g;
              end
            end
            if (gsum > 0.0)
              return '{V: isum / gsum, R: 1.0 / gsum};
            return '{V: 0.0, R: 0.0};
          endfunction

          nettype real wrealavg with wreal_avg;
          nettype ee_t EEnet    with ee_res;
        endpackage

        module leaf_drv import rnm_udn_pkg::*; (
            inout EEnet pin,
            input real  vsrc,
            input real  rsrc,
            output real sensed_v
        );
          assign pin = '{V: vsrc, R: rsrc};
          assign sensed_v = pin.V;
        endmodule

        module mid_wrap import rnm_udn_pkg::*; (
            inout EEnet bus,
            input real  vsrc,
            input real  rsrc,
            output real sensed_v
        );
          leaf_drv u_leaf (.pin(bus), .vsrc(vsrc), .rsrc(rsrc), .sensed_v(sensed_v));
        endmodule

        module udn_top import rnm_udn_pkg::*; (
            input  real v1,
            input  real v2,
            output real avg_out,
            output real ee_v,
            output real ee_r,
            output real leaf_v
        );
          wrealavg vnet;
          assign vnet = v1;
          assign vnet = v2;
          assign avg_out = vnet;

          wrealavg vinit = 1.25;

          EEnet node;
          mid_wrap u_m1 (.bus(node), .vsrc(v1), .rsrc(100.0), .sensed_v(leaf_v));
          assign node = '{V: v2, R: 100.0};
          assign ee_v = node.V;
          assign ee_r = node.R;
        endmodule
    )";

    auto ts = convertInline(sv);
    REQUIRE(ts.find("vnet").has_value());
    REQUIRE(ts.find("vinit").has_value());
    REQUIRE(ts.find("node.V").has_value());
    REQUIRE(ts.find("node.R").has_value());
    REQUIRE(ts.find("u_m1.u_leaf.pin.V").has_value());
    CHECK(ts.signals[*ts.find("vnet")].kind == SignalKind::Wire);
    CHECK(ts.signals[*ts.find("vinit")].kind == SignalKind::Wire);
    CHECK(ts.signals[*ts.find("node.V")].kind == SignalKind::Wire);
    CHECK(ts.signals[*ts.find("u_m1.u_leaf.pin.V")].kind == SignalKind::Wire);
}

TEST_CASE("convert handles wand/wor, fixed foreach, and rejects unresolved multi-driver nets",
          "[convert][nettype][error]") {
    const std::string okSv = R"(
        module wired_and_foreach_m (
            input  logic a,
            input  logic b,
            input  real  arr [3:0],
            output logic y_and,
            output logic y_or,
            output real  sum_r
        );
          wand w_and;
          wor  w_or;
          assign w_and = a;
          assign w_and = b;
          assign w_or  = a;
          assign w_or  = b;
          assign y_and = w_and;
          assign y_or  = w_or;

          always_comb begin
            sum_r = 0.0;
            foreach (arr[k])
              sum_r += arr[k];
          end
        endmodule
    )";
    auto ts = convertInline(okSv);
    REQUIRE(ts.find("w_and").has_value());
    REQUIRE(ts.find("w_or").has_value());
    CHECK(ts.signals[*ts.find("w_and")].kind == SignalKind::Wire);
    CHECK(ts.signals[*ts.find("w_or")].kind == SignalKind::Wire);

    const std::string conflictSv = R"(
        module bad_multi_drv (
            input real a,
            input real b
        );
          nettype real wreal_plain;
          wreal_plain bus;
          assign bus = a;
          assign bus = b;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(conflictSv), ConvertError);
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

TEST_CASE("convert short-circuits constant if, ternary, and &&/||/-> in loops and recursion",
          "[convert][loops][func]") {
    const std::string sv = R"(
        module short_circuit_m (
            input  real  ch [0:3],
            input  real  v,
            output real  diff_sum,
            output real  scaled_v,
            output int   fact4,
            output logic flag
        );
          function automatic int fact(input int n);
            if (n <= 1) return 1;
            else return n * fact(n - 1);
          endfunction

          function automatic real scale_pow2(input real x, input int k);
            return (k <= 0) ? x : scale_pow2(x + x, k - 1);
          endfunction

          real prev;
          always_comb begin
            diff_sum = 0.0;
            flag     = 1'b0;
            prev     = 0.0;
            for (int i = 0; i < 4; i++) begin
              prev = (i > 0) ? ch[i - 1] : 0.0;
              if (i > 0)
                diff_sum += ch[i] - ch[i - 1];
              else
                diff_sum += prev;
              if (i > 0 && ch[i - 1] > 1.0)
                flag = 1'b1;
              if (i == 0 || ch[i - 1] < 0.0)
                flag = flag;
            end
            scaled_v = scale_pow2(v, 3);
            fact4    = fact(4);
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    REQUIRE(ts.find("diff_sum").has_value());
    REQUIRE(ts.find("scaled_v").has_value());
    REQUIRE(ts.find("fact4").has_value());
    CHECK(ts.signals[*ts.find("diff_sum")].kind == SignalKind::Wire);
    CHECK(ts.signals[*ts.find("scaled_v")].kind == SignalKind::Wire);

    // Unbounded symbolic recursion must still hit the inline depth cap and throw ConvertError.
    const std::string unboundedRec = R"(
        module unbounded_rec_m (
            input  int n,
            output int y
        );
          function automatic int bad_fact(input int k);
            if (k <= 1) return 1;
            else return k * bad_fact(k - 1);
          endfunction
          assign y = bad_fact(n);
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(unboundedRec), ConvertError);
}

TEST_CASE("convert handles complex const-eval loop ops, zero repeat, and uwire conflicts",
          "[convert][loops][nettype][error]") {
    const std::string sv = R"(
        module const_ops_m (
            input  real  arr [0:7],
            output real  acc,
            output logic rpt_untouched
        );
          int idx, s, m;
          always_comb begin
            acc = 0.0;
            idx = 0;
            s   = 0;
            m   = 0;
            // Exercises /, %, &, |, ^, <<, >>, >>>, ~, unary -, ternary, extract, concat.
            for (int i = 0; i < 4; i++) begin
              idx = (((i * 3) / 2) % 4) | ((1 << 2) & 4);
              s   = ((idx ^ 0) >> 0) + ((32'sd8 >>> 2) - 2);
              m   = (s >= 0) ? (s & 7) : 0;
              acc += arr[m];
            end
            rpt_untouched = 1'b1;
            repeat (0)
              rpt_untouched = 1'b0;
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    REQUIRE(ts.find("acc").has_value());
    REQUIRE(ts.find("rpt_untouched").has_value());
    auto rptDef = ts.signals[*ts.find("rpt_untouched")].def;
    REQUIRE(rptDef != nullptr);
    REQUIRE(rptDef->constBool().has_value());
    CHECK(*rptDef->constBool() == true);

    const std::string multiWire = R"(
        module multi_wire_err (
            input logic a,
            input logic b,
            output logic y
        );
          wire w;
          assign w = a;
          assign w = b;
          assign y = w;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(multiWire), ConvertError);

    const std::string multiUwire = R"(
        module multi_uwire_err (
            input logic a,
            input logic b,
            output logic y
        );
          uwire uw;
          assign uw = a;
          assign uw = b;
          assign y = uw;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(multiUwire), ConvertError);
}

TEST_CASE("convert never guesses reset by name and supports explicit active-high/low reset and var init",
          "[convert][reset][soundness]") {
    // Regression probe from review §3.1: `first` contains substring "rst", MUST NOT be treated as reset!
    const std::string firstSv = R"(
        module first_probe (
            input  logic       clk,
            input  logic       first,
            input  logic [3:0] d,
            output logic [3:0] q
        );
          always_ff @(posedge clk) begin
            if (first) q <= 4'd5;
            else q <= d;
          end
        endmodule
    )";
    auto tsFirst = convertInline(firstSv);
    auto idQ = tsFirst.find("q");
    REQUIRE(idQ.has_value());
    CHECK(tsFirst.signals[*idQ].kind == SignalKind::State);
    CHECK(tsFirst.signals[*idQ].init == nullptr);

    // Active-high explicit reset only matches `if (rst)`, not `if (!rst)`.
    const std::string activeHighSv = R"(
        module act_hi_m (
            input  logic       clk,
            input  logic       rst,
            input  logic [3:0] d,
            output logic [3:0] q
        );
          always_ff @(posedge clk) begin
            if (rst) q <= 4'd7;
            else q <= d;
          end
        endmodule
    )";
    auto tsWrongPol = convertInline(activeHighSv, {}, {.reset = ResetConfig{"rst", true}});
    CHECK(tsWrongPol.signals[*tsWrongPol.find("q")].init == nullptr);

    auto tsRightPol = convertInline(activeHighSv, {}, {.reset = ResetConfig{"rst", false}});
    REQUIRE(tsRightPol.signals[*tsRightPol.find("q")].init != nullptr);

    // Structural async reset is auto-inferred regardless of signal name (`por_b`, `arst`,
    // reversed `@(negedge por_b or posedge clk)`, or `por_b == 1'b0`), and disabled via
    // `autoAsyncReset = false`.
    const std::string asyncPorSv = R"(
        module async_por_m (
            input  logic       clk,
            input  logic       por_b,
            input  logic [3:0] d,
            output logic [3:0] q
        );
          always_ff @(negedge por_b or posedge clk) begin
            if (por_b == 1'b0) q <= 4'd6;
            else q <= d;
          end
        endmodule
    )";
    auto tsAsyncAuto = convertInline(asyncPorSv);
    REQUIRE(tsAsyncAuto.signals[*tsAsyncAuto.find("q")].init != nullptr);

    auto tsAsyncDisabled = convertInline(asyncPorSv, {}, {.autoAsyncReset = false});
    CHECK(tsAsyncDisabled.signals[*tsAsyncDisabled.find("q")].init == nullptr);

    const std::string asyncHiSv = R"(
        module async_hi_m (
            input  logic       clk,
            input  logic       arst,
            input  logic [3:0] d,
            output logic [3:0] q
        );
          always_ff @(posedge clk or posedge arst) begin
            if (arst) q <= 4'd3;
            else q <= d;
          end
        endmodule
    )";
    auto tsAsyncHi = convertInline(asyncHiSv);
    REQUIRE(tsAsyncHi.signals[*tsAsyncHi.find("q")].init != nullptr);

    // Invalid reset configuration (missing signal or multi-bit signal) throws ConvertError.
    CHECK_THROWS_AS(convertInline(activeHighSv, {}, {.reset = ResetConfig{"missing_rst", true}}),
                    ConvertError);
    CHECK_THROWS_AS(convertInline(activeHighSv, {}, {.reset = ResetConfig{"d", true}}),
                    ConvertError);

    // Module-level variable declaration initializer populates State::init cleanly.
    const std::string varInitSv = R"(
        module var_init_m (
            input  logic       clk,
            output logic [3:0] cnt
        );
          logic [3:0] r = 4'd9;
          always_ff @(posedge clk)
            r <= r + 4'd1;
          assign cnt = r;
        endmodule
    )";
    auto tsVarInit = convertInline(varInitSv);
    REQUIRE(tsVarInit.find("r").has_value());
    CHECK(tsVarInit.signals[*tsVarInit.find("r")].kind == SignalKind::State);
    CHECK(tsVarInit.signals[*tsVarInit.find("r")].init != nullptr);
    CHECK(tsVarInit.signals[*tsVarInit.find("r")].next != nullptr);
}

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

    // 2. Event-driven / level-sensitive always @(vin) (§3.3)
    CHECK_THROWS_AS(convertInline(R"(
        module ev_rnm (input real vin, output real vout);
          always @(vin) vout = 2.0 * vin;
        endmodule
    )"),
                    ConvertError);

    // 3. Blocking assignment (=) to module-level variable inside clocked always_ff (§3.3)
    CHECK_THROWS_AS(convertInline(R"(
        module blk_in_ff (input logic clk, input logic [3:0] d, output logic [3:0] t, output logic [3:0] q);
          always_ff @(posedge clk) begin
            t = d + 4'd1;
            q <= t;
          end
        endmodule
    )"),
                    ConvertError);

    // 4. Non-blocking assignment (<=) inside always_comb
    CHECK_THROWS_AS(convertInline(R"(
        module nba_in_comb (input logic a, output logic y);
          always_comb y <= a;
        endmodule
    )"),
                    ConvertError);

    // 5. #delay in always, initial, always_comb, and intra-assignment <= #1 (§2.1)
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
    CHECK_THROWS_AS(convertInline(R"(
        module dly_intra (input logic clk, input logic d, output logic q);
          always_ff @(posedge clk) q <= #1 d;
        endmodule
    )"),
                    ConvertError);

    // 6. negedge clock and multiple clocks in always_ff and concurrent assertions (§2.1)
    CHECK_THROWS_AS(convertInline(R"(
        module neg_clk (input logic clk, input logic d, output logic q);
          always_ff @(negedge clk) q <= d;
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
        module sva_neg_clk (input logic clk, input logic a);
          p_neg: assert property (@(negedge clk) a);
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

TEST_CASE("convert simplifies slang 32-bit literal width noise and honors configurable loop/inline limits",
          "[convert][simplify]") {
    // 1. `cnt <= cnt + 1` should simplify cleanly to 4-bit Add without zext<32> noise.
    auto tsCnt = convertInline(R"(
        module clean_cnt (input logic clk, input logic rst_n, output logic [3:0] cnt);
          always_ff @(posedge clk or negedge rst_n) begin
            if (!rst_n) cnt <= 4'd0;
            else cnt <= cnt + 1;
          end
        endmodule
    )",
                               {}, {.reset = ResetConfig{"rst_n", true}});
    std::string dumped = ir::dump(tsCnt);
    CHECK(dumped.find("zext<32>") == std::string::npos);

    // 2. Configurable maxLoopIterations: 10-iteration loop fails at cap=8, succeeds at cap=12.
    const std::string loopSv = R"(
        module loop_cap_m (input logic [7:0] x, output logic [7:0] y);
          always_comb begin
            y = 8'd0;
            for (int i = 0; i < 10; i++)
              y = y + x;
          end
        endmodule
    )";
    try {
        (void)convertInline(loopSv, {}, {.maxLoopIterations = 8});
        FAIL("expected ConvertError for loop exceeding maxLoopIterations=8");
    } catch (const ConvertError& err) {
        CHECK(std::string(err.what()).find("8 iterations") != std::string::npos);
    }
    auto tsLoopOk = convertInline(loopSv, {}, {.maxLoopIterations = 12});
    CHECK(tsLoopOk.find("y").has_value());

    // 3. Configurable maxInlineDepth: 4-deep recursion fails at cap=3, succeeds at cap=6.
    const std::string recSv = R"(
        module rec_cap_m (input logic [7:0] x, output logic [7:0] y);
          function automatic logic [7:0] add_n(input int n, input logic [7:0] v);
            if (n <= 0) return v;
            else return add_n(n - 1, v + 8'd1);
          endfunction
          assign y = add_n(4, x);
        endmodule
    )";
    try {
        (void)convertInline(recSv, {}, {.maxInlineDepth = 3});
        FAIL("expected ConvertError for recursion exceeding maxInlineDepth=3");
    } catch (const ConvertError& err) {
        CHECK(std::string(err.what()).find("(3;") != std::string::npos);
    }
    auto tsRecOk = convertInline(recSv, {}, {.maxInlineDepth = 6});
    CHECK(tsRecOk.find("y").has_value());
}

TEST_CASE("convert __mon_has_past clears history when disable iff reset re-asserts mid-trace",
          "[convert][sva][reset]") {
    auto ts = convertInline(R"(
        module mid_reset_past (input logic clk, input logic rst_n, input logic a, input logic b);
          p_rose_guard: assert property (
            @(posedge clk) disable iff (!rst_n)
            $rose(a) |-> b
          );
        endmodule
    )");

    // Find the synthesized has_past monitor and confirm its next-state clears when !rst_n.
    const Signal* hasPast = nullptr;
    for (const auto& s : ts.signals) {
        if (s.isMonitor && s.name.find("__mon_has_past_") == 0) {
            hasPast = &s;
            break;
        }
    }
    REQUIRE(hasPast != nullptr);
    REQUIRE(hasPast->init != nullptr);
    CHECK(hasPast->init->constBool() == false);
    REQUIRE(hasPast->next != nullptr);
    // Non-sticky: next depends directly on rst_n (not `rst_n || has_past`), so re-asserting
    // `!rst_n` mid-trace clears has_past back to 0 on the next tick.
    auto idRst = ts.find("rst_n");
    REQUIRE(idRst.has_value());
    CHECK(hasPast->next->op == Op::Var);
    CHECK(hasPast->next->var() == *idRst);
}

TEST_CASE("convert stress: reset condition syntax matrix, polarity mismatches, and conflicting initializers",
          "[convert][reset][stress]") {
    // 1. Active-low condition syntax variants with structural `negedge r`.
    const std::vector<std::string> activeLowConds = {
        "!r", "~r", "r == 1'b0", "1'b0 == r", "r != 1'b1", "1'b1 != r", "!(r == 1'b1)",
    };
    for (const auto& cond : activeLowConds) {
        DYNAMIC_SECTION("active_low_cond=" << cond) {
            std::string sv = "module m (input logic clk, input logic r, input logic [3:0] d, "
                             "output logic [3:0] q); "
                             "always_ff @(posedge clk or negedge r) begin "
                             "if (" + cond + ") q <= 4'd9; else q <= d; end endmodule";
            auto ts = convertInline(sv);
            auto idQ = ts.find("q");
            REQUIRE(idQ.has_value());
            CHECK(ts.signals[*idQ].init != nullptr);

            // Same syntax must stay unconstrained when autoAsyncReset is disabled.
            auto tsOff = convertInline(sv, {}, {.autoAsyncReset = false});
            CHECK(tsOff.signals[*tsOff.find("q")].init == nullptr);
        }
    }

    // 2. Active-high condition syntax variants with structural `posedge r` (both event orders).
    const std::vector<std::string> activeHighConds = {
        "r", "!(!r)", "r == 1'b1", "1'b1 == r", "r != 1'b0", "1'b0 != r", "!(r == 1'b0)",
    };
    for (const auto& cond : activeHighConds) {
        DYNAMIC_SECTION("active_high_cond=" << cond) {
            std::string sv = "module m (input logic clk, input logic r, input logic [3:0] d, "
                             "output logic [3:0] q); "
                             "always_ff @(posedge r or posedge clk) begin "
                             "if (" + cond + ") q <= 4'd5; else q <= d; end endmodule";
            auto ts = convertInline(sv);
            auto idQ = ts.find("q");
            REQUIRE(idQ.has_value());
            CHECK(ts.signals[*idQ].init != nullptr);
        }
    }

    // 3. Adversarial mismatched polarity / wrong signal / compound condition MUST NOT infer init.
    const std::vector<std::string> nonResetCases = {
        // negedge r with active-high `if (r)` (polarity mismatch)
        "module m (input logic clk, input logic r, input logic [3:0] d, output logic [3:0] q); "
        "always_ff @(posedge clk or negedge r) begin if (r) q <= 4'd1; else q <= d; end endmodule",
        // posedge r with active-low `if (!r)` (polarity mismatch)
        "module m (input logic clk, input logic r, input logic [3:0] d, output logic [3:0] q); "
        "always_ff @(posedge clk or posedge r) begin if (!r) q <= 4'd1; else q <= d; end endmodule",
        // negedge r with `if (!other)` (signal mismatch)
        "module m (input logic clk, input logic r, input logic other, input logic [3:0] d, "
        "output logic [3:0] q); "
        "always_ff @(posedge clk or negedge r) begin if (!other) q <= 4'd1; else q <= d; end "
        "endmodule",
        // compound condition `if (!r && en)` (not an unconditional reset branch)
        "module m (input logic clk, input logic r, input logic en, input logic [3:0] d, "
        "output logic [3:0] q); "
        "always_ff @(posedge clk or negedge r) begin if (!r && en) q <= 4'd1; else q <= d; end "
        "endmodule",
    };
    for (size_t i = 0; i < nonResetCases.size(); ++i) {
        DYNAMIC_SECTION("adversarial_mismatch_" << i) {
            auto ts = convertInline(nonResetCases[i]);
            auto idQ = ts.find("q");
            REQUIRE(idQ.has_value());
            CHECK(ts.signals[*idQ].init == nullptr);
        }
    }

    // 4. Conflicting `initial` block + async reset on the same register raises ConvertError.
    CHECK_THROWS_AS(convertInline(R"(
        module conflict_init (input logic clk, input logic rst_n, input logic [3:0] d,
                              output logic [3:0] q);
          initial q = 4'd1;
          always_ff @(posedge clk or negedge rst_n) begin
            if (!rst_n) q <= 4'd2;
            else q <= d;
          end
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

    // 2. negedge clock hidden inside a child instance.
    CHECK_THROWS_AS(convertInline(R"(
        module child_neg (input logic c, input logic d, output logic q);
          always_ff @(negedge c) q <= d;
        endmodule
        module top_neg_hier (input logic clk, input logic d, output logic q);
          child_neg u_sub (.c(clk), .d(d), .q(q));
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

    // 4. Intra-assignment delay hidden inside nested branch in always_ff.
    CHECK_THROWS_AS(convertInline(R"(
        module nested_delay (input logic clk, input logic en, input logic d, output logic q);
          always_ff @(posedge clk) begin
            if (en) q <= #1 d;
          end
        endmodule
    )"),
                    ConvertError);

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
