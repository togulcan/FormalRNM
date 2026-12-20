# SPDX-License-Identifier: MIT
# Regression 12: Hysteretic buck PWM controller (bounded ripple vs tight overshoot).

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir buck_pwm.sv]
expect_elab_ok buck_pwm -top buck_pwm

expect_hold p_ovp_ceiling  10
expect_hold p_uvp_floor    10
expect_fail p_tight_ripple 10

regression_done
