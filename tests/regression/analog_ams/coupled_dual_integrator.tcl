# SPDX-License-Identifier: MIT
# Regression 22: Coupled dual integrators (exact conservation invariant + exact divergence cycle).

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir coupled_integrator.sv]
expect_elab_ok coupled_integrator -top coupled_integrator

expect_hold p_conserved_sum   12
expect_hold p_diff_bounded_1v 6
expect_fail p_diff_bounded_1v 7

regression_done
