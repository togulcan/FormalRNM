# SPDX-License-Identifier: MIT
# Regression 44: Overlapping-safe ranged sequence delay `##[1:2]`,
# overlapping-trigger bug detection, non-overlapped `|=> ##1`,
# standalone `assert property (##N ...)`, and `$changed` on real signals.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir sva_window_liveness.sv]
expect_elab_ok sva_window_liveness -top sva_window_liveness

expect_hold p_req_ack_window_pass 10
expect_fail p_overlap_bug_caught_fail 8 bmc
expect_fail p_req_ack_fixed2_fail 8 bmc
expect_hold p_standalone_delay2_pass 8
expect_fail p_standalone_delay1_fail 6 bmc

expect_covered c_fast_hs 6 bmc
expect_covered c_slow_hs 6 bmc
expect_covered c_vout_changed 6 bmc

regression_done
