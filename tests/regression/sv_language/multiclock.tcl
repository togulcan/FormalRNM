# SPDX-License-Identifier: MIT
# Regression: multi-clock mode. Semantics are cross-checked against Icarus by tests/cosim.

source [file join [file dirname [info script]] .. common.tcl]

set tmp_dir [file join [file dirname [info script]] .. .. "_tmp_multiclock_[pid]"]
file mkdir $tmp_dir
set case_idx 0

# Converts inline code; expects success if `expected` is empty, else an error containing it.
proc convert_inline {tag multiclock code expected} {
    global tmp_dir case_idx
    set path [file join $tmp_dir "[incr case_idx].sv"]
    set fh [open $path w]
    puts $fh $code
    close $fh
    reset
    read_sv $path
    set_multiclock $multiclock
    elaborate
    set failed [catch {convert} err]
    if {$expected eq ""} {
        if {$failed} { error "\[$tag\] unexpected error: $err" }
    } elseif {!$failed || [string first $expected $err] < 0} {
        error "\[$tag\] expected error containing '$expected', got: $err"
    }
    puts "  OK \[$tag\]"
}

# --- Main design ---------------------------------------------------------------------------
read_sv [file join $::designs_dir multiclock derived_clock_events.sv]
set_multiclock 1
if {[get_option multiclock] ne "1"} { error "multiclock option not readable" }
expect_elab_ok derived_clock_events -top derived_clock_events

foreach p {p_held_level p_reset_now p_sampled_before_edge p_comp_low_before_cross
           p_same_slot_capture} {
    expect_proven $p 8
}
# Not k-inductive: any number of ticks without a clk edge may separate two samples.
foreach p {p_load p_div_toggles p_q2_past} {
    expect_hold $p 8
}
expect_fail p_q2_follows_q_fail 6
expect_fail p_cross_domain_fail 8
# Idle ticks are skipped: reset release plus three rising and two falling comparator edges.
expect_covered c_three_crossings 7
expect_covered c_three_crossings 7 kinduction

# --- The same design needs the option ----------------------------------------------------------
set two_clocks {
    module m (input logic a, b, d, output logic x, y);
      always_ff @(posedge a) x <= d;
      always_ff @(posedge b) y <= x;
    endmodule
}
convert_inline two_clocks_default 0 $two_clocks "--multiclock"
convert_inline two_clocks 1 $two_clocks ""

# --- Zero-delay feedback has no bounded number of deltas ------------------------------------------
convert_inline self_trigger 1 {
    module m (input logic clk, output logic q);
      logic g;
      assign g = clk ^ q;
      always_ff @(posedge g) q <= ~q;
    endmodule
} "event feedback"
convert_inline mutual_trigger 1 {
    module m (input logic clk, output logic a, b);
      always @(posedge clk or posedge b) a <= ~a;
      always @(posedge a) b <= ~b;
    endmodule
} "event feedback"

# --- Single-clock designs keep their verdicts when clk is an ordinary input --------------------------
convert_inline single_clock 1 {
    module m (input logic clk, rst_n, output logic [1:0] n);
      always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) n <= 2'd0;
        else if (n != 2'd2) n <= n + 2'd1;
      p_max: assert property (@(posedge clk) disable iff (!rst_n) n <= 2'd2);
      p_max_fail: assert property (@(posedge clk) disable iff (!rst_n) n < 2'd2);
    endmodule
} ""
expect_proven p_max 6
expect_fail p_max_fail 8

# --- Constant inputs must not be reported as contradictory assumptions --------------------------------
convert_inline frozen_inputs 1 {
    module m (input logic clk, output logic q);
      always_ff @(posedge clk) q <= 1'b1;
      always_comb assume (clk == 1'b0);
      p_true: assert property (@(posedge clk) 1'b1);
    endmodule
} ""
if {[check_assumes -depth 4] ne "OK"} { error "false assumption conflict" }

file delete -force $tmp_dir
regression_done
