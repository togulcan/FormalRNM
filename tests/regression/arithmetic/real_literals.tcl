# SPDX-License-Identifier: MIT
# Real literals keep their exact value: binary fractions with all their digits, and other decimals
# as written rather than as the nearest double.

source [file join [file dirname [info script]] .. common.tcl]

expect_verdicts literals {
    module m (input logic clk, input real x);
      a_x: assume property (@(posedge clk) x == 162.1847076416015625);
      p_many_digits: assert property (@(posedge clk) x * 65536.0 == 10628937.0);
      p_negative: assert property (@(posedge clk) x + (-162.1847076416015625) == 0.0);
      p_decimal: assert property (@(posedge clk) (x - x + 0.1) * 10.0 == 1.0);
      p_scientific: assert property (@(posedge clk) (x - x + 1.0e-9) * 1.0e9 == 1.0);
      p_rounded: assert property (@(posedge clk) x == 162.184707641602);
    endmodule
} {p_many_digits HOLD p_negative HOLD p_decimal HOLD p_scientific HOLD p_rounded FAIL} 1

regression_done
