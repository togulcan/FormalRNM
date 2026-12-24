# SPDX-License-Identifier: MIT
# Stress regression: Exhaustive 16-case negative soundness rejection matrix.
# Verifies every out-of-contract SystemVerilog construct raises a clean ConvertError
# (never silently drops to a free signal, never crashes, and leaves the session usable
# after `reset`), and verifies configurable loop/inline caps fail below threshold and
# succeed once raised.

source [file join [file dirname [info script]] .. common.tcl]

set tmp_dir [file join [file dirname [info script]] .. .. "_tmp_soundness_matrix_[pid]"]
file mkdir $tmp_dir
set case_idx 0

proc expect_convert_error {tag sv_code {expected_substr ""}} {
    global tmp_dir case_idx
    incr case_idx
    set path [file join $tmp_dir "case_${case_idx}_${tag}.sv"]
    set fh [open $path w]
    puts $fh $sv_code
    close $fh

    reset
    read_sv $path
    elaborate
    if {![catch {convert} err]} {
        file delete -force $path
        error "SOUNDNESS FAILURE \[$tag\]: expected ConvertError, but conversion succeeded!"
    }
    file delete -force $path
    if {$expected_substr ne "" && [string first $expected_substr $err] < 0} {
        error "\[$tag\]: expected error containing '$expected_substr', got: $err"
    }
    puts "  OK (rejected \[$tag\]): [string range $err 0 72]"
}

# 1. always_latch (top-level)
expect_convert_error "always_latch_top" {
    module m (input logic en, input logic [3:0] d, output logic [3:0] q);
      always_latch if (en) q = d;
    endmodule
} "always_latch"

# 2. always_latch hidden inside a child module
expect_convert_error "always_latch_child" {
    module sub (input logic en, input logic d, output logic q);
      always_latch if (en) q = d;
    endmodule
    module m (input logic en, input logic d, output logic q);
      sub u (.en(en), .d(d), .q(q));
    endmodule
} "always_latch"

# 3. Level-sensitive block with an incomplete sensitivity list
expect_convert_error "event_driven_rnm" {
    module m (input real vin, gain, output real vout);
      always @(vin) vout = gain * vin;
    endmodule
} "sensitivity list"

# 4. Procedural #delay (block-level `always #5` and inside `always @(posedge clk)`)
expect_convert_error "block_delay" {
    module m (input logic a, output logic y);
      always #5 y = a;
    endmodule
} "delay"

expect_convert_error "proc_delay_in_clocked" {
    module m (input logic clk, input logic d, output logic q);
      always @(posedge clk) begin
        #5;
        q <= d;
      end
    endmodule
} "delay"

# 5. Derived / internally driven clock `@(posedge comp_out)` & X/Z-observing contexts, latches
expect_convert_error "derived_clock_comp_out" {
    module m (input real vin, output logic comp_out, output logic [3:0] cnt);
      assign comp_out = (vin > 1.0);
      always @(posedge comp_out) cnt <= cnt + 4'd1;
    endmodule
} "derived or internally driven clock"

expect_convert_error "case_equality_x" {
    module m (input logic [3:0] a, output logic y);
      assign y = (a === 4'b1x0z);
    endmodule
} "X/Z"

expect_convert_error "plain_case_x_item" {
    module m (input logic [1:0] sel, output logic y);
      always_comb begin
        case (sel)
          2'b1x: y = 1'b1;
          default: y = 1'b0;
        endcase
      end
    endmodule
} "X/Z"

expect_convert_error "inferred_latch" {
    module m (input logic en, input logic a, output logic y);
      always_comb if (en) y = a;
    endmodule
} "latch inferred for 'y'"

expect_convert_error "undriven_internal_clock" {
    module m (input logic d, output logic q);
      logic ck;
      always_ff @(posedge ck) q <= d;
    endmodule
} "undriven internal signal"

# 6. $realtime unsupported system function
expect_convert_error "realtime_sysfn" {
    module m (output real t);
      assign t = $realtime;
    endmodule
} "unsupported system function"

# 7. Mixed posedge/negedge clock edges in always_ff and in SVA property
expect_convert_error "mixed_edge_ff" {
    module m (input logic clk, input logic d, output logic q1, output logic q2);
      always_ff @(posedge clk) q1 <= d;
      always_ff @(negedge clk) q2 <= d;
    endmodule
} "multiple clock domains or mixed clock edges"

expect_convert_error "mixed_edge_sva" {
    module m (input logic clk, input logic d, output logic q);
      always_ff @(posedge clk) q <= d;
      p: assert property (@(negedge clk) q == d);
    endmodule
} "multiple clock domains or mixed clock edges"

# 8. Dual clocks (top-level and hidden inside child module)
expect_convert_error "dual_clk_top" {
    module m (input logic c1, input logic c2, input logic d, output logic q1, output logic q2);
      always_ff @(posedge c1) q1 <= d;
      always_ff @(posedge c2) q2 <= d;
    endmodule
} "multiple clock"

expect_convert_error "dual_clk_child" {
    module sub (input logic c, input logic d, output logic q);
      always_ff @(posedge c) q <= d;
    endmodule
    module m (input logic c1, input logic c2, input logic d, output logic q1, output logic q2);
      always_ff @(posedge c1) q1 <= d;
      sub u (.c(c2), .d(d), .q(q2));
    endmodule
} "multiple clock"

# 9. Gated clock `@(posedge clk iff en)`
expect_convert_error "gated_clock_iff" {
    module m (input logic clk, input logic en, input logic d, output logic q);
      always_ff @(posedge clk iff en) q <= d;
    endmodule
} "iff"

# 10. Multi-event sensitivity list with mismatched async reset polarity
expect_convert_error "bad_async_polarity" {
    module m (input logic clk, input logic rst_n, input logic d, output logic q);
      always_ff @(posedge clk or negedge rst_n) begin
        if (rst_n) q <= 1'b0;
        else q <= d;
      end
    endmodule
} "asynchronous reset branch"

# 11. Non-blocking `<=` inside always_comb and inside initial
expect_convert_error "nba_in_comb" {
    module m (input logic a, output logic y);
      always_comb y <= a;
    endmodule
} "non-blocking"

expect_convert_error "nba_in_initial" {
    module m (output logic q);
      initial q <= 1'b1;
    endmodule
} "non-blocking"

# 12. Multiple drivers (two always_ff, two always_comb, mixed comb+seq, overlapping slices)
expect_convert_error "multi_ff_driver" {
    module m (input logic clk, input logic a, input logic b, output logic q);
      always_ff @(posedge clk) q <= a;
      always_ff @(posedge clk) q <= b;
    endmodule
} "multiple sequential drivers"

expect_convert_error "multi_comb_driver" {
    module m (input logic a, input logic b, output logic y);
      assign y = a;
      assign y = b;
    endmodule
} "multiple drivers"

expect_convert_error "mixed_comb_seq_driver" {
    module m (input logic clk, input logic a, input logic b, output logic q);
      assign q = a;
      always_ff @(posedge clk) q <= b;
    endmodule
} "both sequential and combinational"

expect_convert_error "overlapping_slices" {
    module m (input logic [2:0] a, input logic [2:0] b, output logic [3:0] y);
      assign y[3:1] = a;
      assign y[2:0] = b;
    endmodule
} "overlapping bit slice"

# 13. Combinational loops (direct cycle, zero-masked cycle, partial-bit always_comb latch)
expect_convert_error "comb_cycle_3wire" {
    module m (output logic a, output logic b, output logic c);
      assign a = ~c;
      assign b = a;
      assign c = b;
    endmodule
} "combinational loop"

expect_convert_error "comb_loop_zero_masked" {
    module m (output logic [3:0] a, output logic [3:0] b);
      assign a = b * 4'd0;
      assign b = a;
    endmodule
} "combinational loop"

expect_convert_error "partial_bit_latch_loop" {
    module m (input logic [3:0] x, output logic [3:0] y);
      always_comb begin
        y[0] = x[0];
        y[1] = x[1];
        y[2] = x[2];
      end
    endmodule
} "latch inferred for 'y'"

# 14. Multiple initial blocks driving the same register
expect_convert_error "duplicate_initial_blocks" {
    module m (output logic q);
      initial q = 1'b0;
      initial q = 1'b1;
    endmodule
} "multiple initial blocks"

# 15. Conflicting edges on same clock (`posedge clk or negedge clk`)
expect_convert_error "conflicting_clk_edges" {
    module m (input logic clk, input logic d, output logic q);
      always_ff @(posedge clk or negedge clk) q <= d;
    endmodule
} "conflicting edges"

# Concatenation targets whose result would depend on evaluation order, and streaming targets.
expect_convert_error "concat_target_overlap" {
    module m (input logic [7:0] x, output logic [3:0] a);
      always_comb {a, a} = x;
    endmodule
} "more than once"
expect_convert_error "concat_target_slice_overlap" {
    module m (input logic [4:0] x, output logic [3:0] a);
      assign {a[3:1], a[1:0]} = x;
    endmodule
} "more than once"
expect_convert_error "concat_target_latch" {
    module m (input logic en, input logic [1:0] x, output logic a, b);
      always_comb if (en) {a, b} = x;
    endmodule
} "latch inferred"
expect_convert_error "streaming_target" {
    module m (input logic [7:0] x, output logic [7:0] a);
      assign {<<{a}} = x;
    endmodule
} "unsupported assignment target"

# 16. Configurable loop unroll cap: fails at cap=4, then succeeds once raised to cap=12!
set loop_path [file join $tmp_dir "case_loop_cap.sv"]
set fh [open $loop_path w]
puts $fh {
    module loop_cap_dut (input logic [7:0] x, output logic [7:0] y);
      always_comb begin
        y = 8'd0;
        for (int i = 0; i < 10; i++)
          y = y + x;
        p_mul10: assert (y == (x * 8'd10));
      end
    endmodule
}
close $fh

reset
read_sv $loop_path
elaborate -top loop_cap_dut
set_max_loop_iterations 4
if {![catch {convert} err]} {
    file delete -force $tmp_dir
    error "expected ConvertError for 10-iter loop with max_loop_iterations=4"
}
puts "  OK (loop cap=4 rejected): [string range $err 0 72]"
set_max_loop_iterations 12
expect_proven p_mul10 2

file delete -force $tmp_dir
regression_done
