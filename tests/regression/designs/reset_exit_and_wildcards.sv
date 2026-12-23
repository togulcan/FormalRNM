// SPDX-License-Identifier: MIT
// First cycle after reset release is checked, X literals are arbitrary values, and
// casez / casex / case inside / ==? match with 2-state wildcard masks.
module reset_exit_and_wildcards (
    input  logic       clk,
    input  logic       rst_n,
    input  logic       start,
    input  logic [3:0] a,
    input  real        vin,
    output logic       ack,
    output logic [1:0] z_sel,
    output logic [1:0] x_sel,
    output logic [1:0] in_sel,
    output logic [1:0] band,
    output logic       dont_care
);
  // Deliberate bug: a start that rises exactly at reset release is never acknowledged.
  logic released;
  always_ff @(posedge clk or negedge rst_n)
    if (!rst_n) released <= 1'b0;
    else        released <= 1'b1;
  assign ack = start && released;

  always_comb
    casez (a)
      4'b1???: z_sel = 2'd3;
      4'b01??: z_sel = 2'd2;
      4'b001?: z_sel = 2'd1;
      default: z_sel = 2'd0;
    endcase

  always_comb
    casex (a)
      4'b1xx1: x_sel = 2'd3;
      4'bz1x0: x_sel = 2'd2;
      default: x_sel = 2'd0;
    endcase

  always_comb
    case (a) inside
      [4'd1 : 4'd3], 4'd9: in_sel = 2'd1;
      4'b11?0:             in_sel = 2'd2;
      [4'd13 : $]:         in_sel = 2'd3;
      default:             in_sel = 2'd0;
    endcase

  always_comb
    case (vin) inside
      [0.0 : 1.0]: band = 2'd1;
      [1.0 : 2.5]: band = 2'd2;
      default:     band = 2'd0;
    endcase

  always_comb
    case (a[1:0])
      2'd0:    dont_care = 1'b0;
      2'd1:    dont_care = 1'b1;
      default: dont_care = 'x;
    endcase

`ifdef FORMAL
  p_reset_exit_fail: assert property (@(posedge clk) disable iff (!rst_n) $rose(start) |-> ack);
  p_after_exit: assert property (@(posedge clk) disable iff (!rst_n)
      ($rose(start) && $past(rst_n)) |-> ack);

  p_casez: assert property (@(posedge clk)
      z_sel == (a[3] ? 2'd3 : a[2] ? 2'd2 : a[1] ? 2'd1 : 2'd0));
  p_casex: assert property (@(posedge clk)
      x_sel == ((a[3] && a[0]) ? 2'd3 : (a[2] && !a[0]) ? 2'd2 : 2'd0));
  p_inside: assert property (@(posedge clk)
      in_sel == (((a >= 4'd1 && a <= 4'd3) || a == 4'd9) ? 2'd1
                 : (a == 4'd12 || a == 4'd14) ? 2'd2 : (a >= 4'd13) ? 2'd3 : 2'd0));
  p_real_band: assert property (@(posedge clk)
      band == ((vin >= 0.0 && vin <= 1.0) ? 2'd1 : (vin > 1.0 && vin <= 2.5) ? 2'd2 : 2'd0));
  p_wild_eq: assert property (@(posedge clk) (a ==? 4'b1x0x) == (a[3] && !a[1]));
  p_wild_ne: assert property (@(posedge clk) (a !=? 4'b?1??) == !a[2]);
  p_inside_expr: assert property (@(posedge clk)
      (a inside {4'b00??, [4'd8 : 4'd9]}) == (a <= 4'd3 || a == 4'd8 || a == 4'd9));

  p_x_known: assert property (@(posedge clk) !a[1] |-> dont_care == a[0]);
  p_x_not_zero_fail: assert property (@(posedge clk) dont_care |-> a[1:0] == 2'd1);
  p_x_not_one_fail: assert property (@(posedge clk) a[1] |-> dont_care);
`endif
endmodule
