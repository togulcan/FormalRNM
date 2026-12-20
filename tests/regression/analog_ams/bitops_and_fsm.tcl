# SPDX-License-Identifier: MIT
# Regression 14: Multi-rail power sequencer FSM gated by analog comparators.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir power_sequencer_fsm.sv]
expect_elab_ok power_sequencer_fsm -top power_sequencer_fsm

expect_hold p_power_order         8
expect_hold p_ready_requires_both 8
expect_hold p_no_skip_to_ready    8

# S_READY requires 3 transitions (IDLE -> RAIL_A -> RAIL_B -> READY):
# holds at depth 3 (cycles 0..2), fails at depth 5 (reachable at cycle 3).
expect_hold p_ready_unreachable   3
expect_fail p_ready_unreachable   5

regression_done
