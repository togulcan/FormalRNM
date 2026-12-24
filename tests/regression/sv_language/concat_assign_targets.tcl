# SPDX-License-Identifier: MIT
# Regression: concatenations on the left-hand side of assignments.
# tests/cosim/single_clock/concat_targets.sv compares the same feature with Icarus.

source [file join [file dirname [info script]] .. common.tcl]

frnm::read [file join $::designs_dir concat_assign_targets.sv]
expect_elab_ok concat_assign_targets -top concat_assign_targets

foreach p {p_carry p_blocking p_array p_struct} {
    expect_proven $p 2
}
expect_fail p_carry_lost_fail 1

regression_done
