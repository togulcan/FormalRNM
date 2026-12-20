# SPDX-License-Identifier: MIT
# Regression 24: First-order 1-bit Delta-Sigma modulator (inductive integrator stability).

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir delta_sigma_1bit.sv]
expect_elab_ok delta_sigma_1bit -top delta_sigma_1bit

expect_hold p_integrator_stable 12
expect_fail p_overtight_bound   12

regression_done
