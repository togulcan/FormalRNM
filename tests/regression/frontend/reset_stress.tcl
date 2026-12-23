# SPDX-License-Identifier: MIT
# Stress regression: Reset corner cases across 3-level hierarchy, mixed async
# active-low/active-high, struct/array resets, false-friend names (`first`, `burst`,
# `worst`), synchronous reset override, `initial`/var-decl initializers under `-none`,
# omitted-register bug detection, and 3-tick `$past(pulse, 3)` mid-trace reset recovery.

source [file join [file dirname [info script]] .. common.tcl]

read_sv [file join $::designs_dir reset_corner_cases_stress.sv]
expect_elab_ok reset_corner_cases_stress -top reset_corner_cases_stress

# --- Phase 1: Default structural async-reset auto-inference -----------------
expect_proven p_hier_cnt_bound 6
expect_proven p_arst_cnt_bound 6
expect_proven p_struct_rail_bound 6
expect_proven p_array_lanes_bound 6
expect_proven p_past3_mid_reset 8
expect_fail p_past3_across_reset_fail 6
expect_proven p_initial_blk_bound 6
expect_proven p_var_init_bound 6

# False-friend names, omitted reset reg, and unconfigured sync reset MUST all fail!
expect_fail p_first_not_reset_fail 4 bmc
expect_fail p_burst_not_reset_fail 4 bmc
expect_fail p_worst_not_reset_fail 4 bmc
expect_fail p_forgot_rst_fail 4 bmc
expect_fail p_sync_rst_eq_11 4 bmc

# --- Phase 2: `set_reset -none` disables ALL async-reset auto-inference -----
set_reset -none
expect_fail p_hier_cnt_bound 3 bmc
expect_fail p_arst_cnt_bound 3 bmc
expect_fail p_struct_rail_bound 3 bmc
expect_fail p_array_lanes_bound 3 bmc

# Explicit `initial` blocks and var-decl initializers STILL hold under `-none`!
expect_proven p_initial_blk_bound 6
expect_proven p_var_init_bound 6

# --- Phase 3: Explicit `set_reset sync_rst -active_high` --------------------
# Extracts ONLY `sync_rst` (does NOT silently also extract `por_b` / `arst`).
set_reset sync_rst -active_high
expect_proven p_sync_rst_eq_11 5
expect_fail p_hier_cnt_bound 3 bmc
expect_fail p_arst_cnt_bound 3 bmc

# --- Phase 4: Explicit `set_reset por_b -active_low` ------------------------
# Resolves through 3 levels of hierarchy (`por_b -> n_rst -> clr_n`), leaves `arst` free.
set_reset por_b -active_low
expect_proven p_hier_cnt_bound 6
expect_proven p_struct_rail_bound 6
expect_proven p_array_lanes_bound 6
expect_fail p_arst_cnt_bound 3 bmc
expect_fail p_sync_rst_eq_11 3 bmc

# --- Phase 5: `clear_reset` restores default structural auto-inference ------
clear_reset
expect_proven p_hier_cnt_bound 6
expect_proven p_arst_cnt_bound 6
expect_proven p_past3_mid_reset 8
expect_fail p_past3_across_reset_fail 6

regression_done
