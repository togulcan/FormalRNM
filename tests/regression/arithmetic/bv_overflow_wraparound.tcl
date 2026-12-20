# SPDX-License-Identifier: MIT
# Regression 20: 4-bit counter wrap-around at exact cycle 16 (deep BMC depth check).

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir wrapping_counter.sv]
expect_elab_ok wrapping_counter -top wrapping_counter

expect_hold p_wrapped_means_zero 18
expect_hold p_never_wraps        16
expect_fail p_never_wraps        17

regression_done
