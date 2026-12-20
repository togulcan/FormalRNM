# SPDX-License-Identifier: MIT
# Stress regression: Bandgap 5-bit signed binary-search trim calibration with PTAT
# temperature drift — proves +/-20 mV calibration accuracy, 6-cycle convergence,
# positive/negative signed trim covers, and catches impossible +/-2 mV sub-LSB spec.

source [file join [file dirname [info script]] .. common.tcl]

read_sv [file join $::designs_dir bandgap_trim_calibration_stress.sv]
expect_elab_ok bandgap_trim_calibration_stress -top bandgap_trim_calibration_stress

set_jobs 4
expect_proven p_cal_step_valid 6
expect_proven p_done_iff_step6 6
expect_hold p_cal_completes_in_6 10
expect_hold p_cal_accuracy_20mv 10

# Impossible +/- 2 mV spec (step size is 10 mV) must FAIL after calibration converges (cycle >= 6).
expect_fail p_false_sub_lsb_2mv 10 bmc

# Both positive and negative signed trim corners must be reachable!
expect_covered c_cal_done_pos_trim 10
expect_covered c_cal_done_neg_trim 10
expect_unreachable c_step7_unreach 10

# Consistency check: BMC with COI disabled agrees on calibration accuracy & failure.
set_coi false
expect_hold p_cal_accuracy_20mv 10
expect_fail p_false_sub_lsb_2mv 10 bmc

regression_done
