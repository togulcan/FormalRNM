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
