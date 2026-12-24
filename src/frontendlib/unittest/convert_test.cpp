// SPDX-License-Identifier: MIT
// Unit tests for slang AST -> formalrnm::ir::TransitionSystem conversion.

#include "convert.hpp"
#include "frontend_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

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
    CHECK(regStorage(tsNoRst, "cnt").kind == SignalKind::State);
    CHECK(regStorage(tsNoRst, "cnt").init == nullptr);
    CHECK(regStorage(tsNoRst, "cnt").next != nullptr);
    CHECK(regStorage(tsNoRst, "v_hold").kind == SignalKind::State);
    CHECK(regStorage(tsNoRst, "v_hold").init == nullptr);
    CHECK(regStorage(tsNoRst, "v_hold").next != nullptr);

    // By default, structural async reset `@(posedge clk or negedge rst_n)` populates State::init.
    auto ts = convertInline(sv);

    CHECK(regStorage(ts, "cnt").kind == SignalKind::State);
    CHECK(regStorage(ts, "cnt").sort == Sort::bv(4));
    CHECK(regStorage(ts, "cnt").init != nullptr);
    CHECK(regStorage(ts, "cnt").next != nullptr);

    CHECK(regStorage(ts, "v_hold").kind == SignalKind::State);
    CHECK(regStorage(ts, "v_hold").sort.isReal());
    CHECK(regStorage(ts, "v_hold").init != nullptr);
    CHECK(regStorage(ts, "v_hold").next != nullptr);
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
    REQUIRE(regStorage(tsAsyncAuto, "q").init != nullptr);

    auto tsAsyncDisabled = convertInline(asyncPorSv, {}, {.autoAsyncReset = false});
    CHECK(regStorage(tsAsyncDisabled, "q").kind == SignalKind::State);
    CHECK(regStorage(tsAsyncDisabled, "q").init == nullptr);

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
    REQUIRE(regStorage(tsAsyncHi, "q").init != nullptr);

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
            CHECK(ts.signals[*idQ].kind == SignalKind::Wire); // async override
            CHECK(regStorage(ts, "q").init != nullptr);

            // Same syntax must stay unconstrained when autoAsyncReset is disabled.
            auto tsOff = convertInline(sv, {}, {.autoAsyncReset = false});
            CHECK(regStorage(tsOff, "q").init == nullptr);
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
            CHECK(ts.signals[*idQ].kind == SignalKind::Wire); // async override
            CHECK(regStorage(ts, "q").init != nullptr);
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
            CHECK_THROWS_AS(convertInline(nonResetCases[i]), ConvertError);
        }
    }

    // 4. Conflicting `initial` block + async reset emits a warning and uses explicit `initial`.
    {
        auto tsConflict = convertInline(R"(
            module conflict_init (input logic clk, input logic rst_n, input logic [3:0] d,
                                  output logic [3:0] q);
              initial q = 4'd1;
              always_ff @(posedge clk or negedge rst_n) begin
                if (!rst_n) q <= 4'd2;
                else q <= d;
              end
            endmodule
        )");
        CHECK_FALSE(tsConflict.warnings.empty());
        auto idQ = tsConflict.find("q");
        REQUIRE(idQ.has_value());
        REQUIRE(regStorage(tsConflict, "q").init != nullptr);
        CHECK(regStorage(tsConflict, "q").init->op == Op::ConstBV);
        CHECK(regStorage(tsConflict, "q").init->bits()[0]); // 4'd1 (explicit initial wins)
        CHECK_FALSE(regStorage(tsConflict, "q").init->bits()[1]);
    }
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

    // 6. Level-sensitive event control @(vin).
    const std::string levelEvent = R"(
        module level_ev (
            input  real vin,
            output real vout
        );
          always @(vin) vout = vin + 1.0;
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

TEST_CASE("convert preserves blocking assignments in clocked blocks as State next-state",
          "[convert][blocking]") {
    const std::string sv = R"(
        module blocking_seq (
            input  logic clk,
            input  logic rst_n,
            input  real  vin,
            output real  vout
        );
          always @(posedge clk or negedge rst_n) begin
            if (!rst_n) begin
              vout = 0.25;
            end else begin
              real tmp;
              tmp = vin + 1.0;
              vout = tmp * 2.0;
            end
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    auto idVout = ts.find("vout");
    REQUIRE(idVout.has_value());
    const Signal flop = regStorage(ts, "vout");
    CHECK(flop.kind == SignalKind::State);
    CHECK(flop.init != nullptr);
    CHECK(flop.next != nullptr);
    CHECK_FALSE(ts.find("tmp").has_value());
}

TEST_CASE("convert models X/Z literals as arbitrary inputs", "[convert][xstate]") {
    // Fully unknown literals (from any syntax) become a fresh input plus one warning per site.
    for (const char* rhs : {"'x", "'z", "8'bx", "8'hzz"}) {
        INFO(rhs);
        auto ts = convertInline(std::string("module m (output logic [7:0] y); assign y = ") + rhs +
                                "; endmodule");
        const auto x = ts.find("__x_0");
        REQUIRE(x.has_value());
        CHECK(ts.signals[*x].kind == SignalKind::Input);
        CHECK(ts.signals[*x].sort.width == 8);
        REQUIRE(ts.warnings.size() == 1);
        CHECK(ts.warnings[0].find("arbitrary value") != std::string::npos);
    }

    // Two literals are independent unknowns.
    auto two = convertInline("module m (output logic a, output logic b); assign a = 'x; "
                             "assign b = 'x; endmodule");
    CHECK(two.find("__x_1").has_value());

    auto param = convertInline("module m (output logic [3:0] y); "
                               "localparam logic [3:0] P = 4'b10x1; assign y = P; endmodule");
    CHECK(param.find("__x_0").has_value());

    // Operators that observe X cannot be modelled in 2-state logic.
    using Catch::Matchers::ContainsSubstring;
    CHECK_THROWS_WITH(convertInline("module m (input logic [3:0] a, output logic y); "
                                    "assign y = (a === 4'b1xxx); endmodule"),
                      ContainsSubstring("X/Z"));
    CHECK_THROWS_WITH(convertInline("module m (input logic a, output logic y); "
                                    "assign y = (a !== 1'bz); endmodule"),
                      ContainsSubstring("X/Z"));
}

TEST_CASE("convert reports inferred latches separately from combinational loops",
          "[convert][latch][error]") {
    using Catch::Matchers::ContainsSubstring;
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

TEST_CASE("convert does not infer synchronous reset initial state from signal names",
          "[convert][reset]") {
    const std::string sv = R"(
        module name_not_reset (
            input  logic       clk,
            input  logic       burst,
            input  logic       first,
            input  logic       worst,
            input  logic       sync_rst,
            output logic [3:0] q_burst,
            output logic [3:0] q_first,
            output logic [3:0] q_worst,
            output logic [3:0] q_sync
        );
          always_ff @(posedge clk) begin
            if (burst) q_burst <= 4'd0;
            else       q_burst <= q_burst + 4'd1;
          end
          always_ff @(posedge clk) begin
            if (first) q_first <= 4'd0;
            else       q_first <= q_first + 4'd1;
          end
          always_ff @(posedge clk) begin
            if (worst) q_worst <= 4'd0;
            else       q_worst <= q_worst + 4'd1;
          end
          always_ff @(posedge clk) begin
            if (sync_rst) q_sync <= 4'd0;
            else          q_sync <= q_sync + 4'd1;
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    for (const char* name : {"q_burst", "q_first", "q_worst", "q_sync"}) {
        auto id = ts.find(name);
        REQUIRE(id.has_value());
        CHECK(ts.signals[*id].kind == SignalKind::State);
        CHECK(ts.signals[*id].init == nullptr);
        CHECK(ts.signals[*id].next != nullptr);
    }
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

TEST_CASE("convert handles initial + always @* order-independently and applies module var initializers",
          "[convert][init]") {
    const std::string initBefore = R"(
        module init_before (input logic a, output logic x);
          initial x = 1'b0;
          always @* x = a;
        endmodule
    )";
    const std::string initAfter = R"(
        module init_after (input logic a, output logic x);
          always @* x = a;
          initial x = 1'b0;
        endmodule
    )";
    auto tsBefore = convertInline(initBefore);
    auto tsAfter = convertInline(initAfter);
    CHECK(tsBefore.signals[*tsBefore.find("x")].kind == SignalKind::Wire);
    CHECK(tsAfter.signals[*tsAfter.find("x")].kind == SignalKind::Wire);
    CHECK_FALSE(tsBefore.warnings.empty());
    CHECK_FALSE(tsAfter.warnings.empty());

    const std::string varInitSv = R"(
        module var_init_m (
            input  logic clk,
            output real  v_reg,
            output real  v_const
        );
          real v_reg_i = 1.25;
          real k_const = 2.5;
          always_ff @(posedge clk) v_reg_i <= v_reg_i + 0.25;
          assign v_reg = v_reg_i;
          assign v_const = k_const;
        endmodule
    )";
    auto tsVar = convertInline(varInitSv);
    auto idReg = tsVar.find("v_reg_i");
    auto idConst = tsVar.find("k_const");
    REQUIRE(idReg.has_value());
    REQUIRE(idConst.has_value());
    CHECK(tsVar.signals[*idReg].kind == SignalKind::State);
    CHECK(tsVar.signals[*idReg].init != nullptr);
    CHECK(tsVar.signals[*idConst].kind == SignalKind::Wire);
    CHECK(tsVar.signals[*idConst].def != nullptr);

    // Unsigned >>> in constant-folded loop bound (`8'h80 >>> 1 == 64`, NOT 192!).
    const std::string constUnsignedAshr = R"(
        module const_ashr_m (output logic [7:0] res);
          always_comb begin
            if ((8'h80 >>> 1) == 8'h40)
              res = 8'hAA;
            else
              res = 8'h55;
          end
        endmodule
    )";
    auto tsAshr = convertInline(constUnsignedAshr);
    auto def = tsAshr.signals[*tsAshr.find("res")].def;
    REQUIRE(def != nullptr);
    CHECK(def->op == Op::ConstBV);
    // 8'hAA = 0b10101010 -> LSB is 0, MSB is 1.
    REQUIRE(def->bits().size() == 8);
    CHECK(def->bits()[0] == false);
    CHECK(def->bits()[1] == true);
    CHECK(def->bits()[7] == true);
}

TEST_CASE("convert marks the global clock unless the design reads it as data",
          "[convert][clock]") {
    auto edgeOf = [](const TransitionSystem& ts, const std::string& name) {
        return ts.signals.at(ts.find(name).value()).clockEdge;
    };
    auto clockWarnings = [](const TransitionSystem& ts) {
        std::vector<std::string> out;
        for (const auto& w : ts.warnings) {
            if (w.find("is read as data") != std::string::npos)
                out.push_back(w);
        }
        return out;
    };
    // `extra` is placed in a design with a clocked child behind a pass-through port.
    auto design = [](const std::string& extra, const std::string& edge = "posedge") {
        return "module child (input logic ck, input logic d, output logic q);\n"
               "  always_ff @(" + edge + " ck) q <= d;\nendmodule\n"
               "module m (input logic clk, input logic en, output logic q, output logic g);\n"
               "  child u (.ck(clk), .d(en), .q(q));\n" + extra + "\nendmodule\n";
    };

    SECTION("a clock that is only used for its edge is marked, with its aliases") {
        auto ts = convertInline(design("assign g = en; p: assert property (@(posedge clk) q |=> 1);"));
        CHECK(edgeOf(ts, "clk") == ClockEdge::Pos);
        CHECK(edgeOf(ts, "u.ck") == ClockEdge::Pos);
        CHECK(edgeOf(ts, "en") == ClockEdge::None);
        CHECK(edgeOf(ts, "q") == ClockEdge::None);
        CHECK(clockWarnings(ts).empty());

        auto neg = convertInline(design("assign g = en;", "negedge"));
        CHECK(edgeOf(neg, "clk") == ClockEdge::Neg);
        CHECK(edgeOf(neg, "u.ck") == ClockEdge::Neg);
    }
    SECTION("a clock that is read as data keeps its value and is reported") {
        const std::pair<std::string, std::string> cases[] = {
            {"assign g = clk & en;", "'g'"},
            {"assign g = u.ck & en;", "'g'"},
            {"always_ff @(posedge clk) g <= ~clk;", "'g'"},
            {"p_lvl: assert property (@(posedge clk) !clk);", "'p_lvl' at "},
            {"p_past: assert property (@(posedge clk) en |=> $past(clk));", "an assertion;"},
        };
        for (const auto& [extra, reader] : cases) {
            INFO(extra);
            auto ts = convertInline(design(extra));
            CHECK(edgeOf(ts, "clk") == ClockEdge::None);
            CHECK(edgeOf(ts, "u.ck") == ClockEdge::None);
            auto warnings = clockWarnings(ts);
            REQUIRE(warnings.size() == 1);
            INFO(warnings[0]);
            CHECK(warnings[0].find("read as data by " + reader) != std::string::npos);
        }
    }
    SECTION("multi-clock mode has no global clock") {
        auto ts = convertInline(design("assign g = clk & en;"), {}, {.multiClock = true});
        CHECK(edgeOf(ts, "clk") == ClockEdge::None);
        CHECK(clockWarnings(ts).empty());
    }
}
