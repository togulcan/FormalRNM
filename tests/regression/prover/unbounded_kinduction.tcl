# SPDX-License-Identifier: MIT
# Regression 29: Unbounded k-Induction proofs (PROVEN for ALL cycles 0..infinity)
# across real mixed-signal SV-RNM benchmarks + disproving real bugs under k-induction.

source [file join [file dirname [info script]] .. common.tcl]

# 1. Coupled dual integrators: exact conservation law v1 + v2 == 2.0 (PROVEN at k=1)
read [file join $::designs_dir coupled_integrator.sv]
expect_elab_ok coupled_integrator -top coupled_integrator
expect_proven p_conserved_sum   5
expect_fail   p_diff_bounded_1v 8 kinduction

# 2. First-order 1-bit Delta-Sigma modulator: |acc| <= 1.8 (PROVEN at k=1)
reset
read [file join $::designs_dir delta_sigma_1bit.sv]
expect_elab_ok delta_sigma_1bit -top delta_sigma_1bit
expect_proven p_integrator_stable 5
expect_fail   p_overtight_bound   5 kinduction

# 3. Discrete-time LDO regulator: vout <= VREF & disable drops pgood (PROVEN at k=1)
reset
read [file join $::examples_dir ldo_regulator.sv]
expect_elab_ok ldo_regulator -top ldo_regulator
expect_proven p_vout_bounded_high   5
expect_proven p_disabled_no_pgood   5
expect_fail   p_always_pgood_when_en 5 kinduction

# 4. RC low-pass filter: convex bounds 0 <= y <= 1 (PROVEN at k=1)
reset
read [file join $::designs_dir rc_lowpass.sv]
expect_elab_ok rc_lowpass -top rc_lowpass
expect_proven p_convex_bounds 5
expect_fail   p_below_0v60    6 kinduction

# 5. UVLO monitor: deglitcher & hysteresis invariants (PROVEN at k=1), offset bug (FAIL)
reset
read [file join $::examples_dir uvlo_monitor.sv]
expect_elab_ok uvlo_monitor -top uvlo_monitor
expect_proven p_reset_when_low   5
expect_proven p_hysteresis_holds 5
expect_fail   p_no_glitch_reset  10 kinduction

# 6. H-bridge dead-time & shoot-through safety (PROVEN unboundedly!)
reset
read [file join $::designs_dir hbridge_deadtime.sv]
expect_elab_ok hbridge_deadtime -top hbridge_deadtime
expect_proven p_no_shoot_through  5
expect_proven p_ocp_blanks_gates  5
expect_proven p_deadtime_lo_to_hi 5

# 7. PLL charge-pump rail clamping & hold (PROVEN unboundedly!)
reset
read [file join $::designs_dir pll_charge_pump.sv]
expect_elab_ok pll_charge_pump -top pll_charge_pump
expect_proven p_clamped_rails  5
expect_proven p_balanced_holds 5

# 8. Power sequencer FSM safety invariants (PROVEN unboundedly!)
reset
read [file join $::designs_dir power_sequencer_fsm.sv]
expect_elab_ok power_sequencer_fsm -top power_sequencer_fsm
expect_proven p_power_order         5
expect_proven p_ready_requires_both 5
expect_proven p_no_skip_to_ready    5

regression_done
