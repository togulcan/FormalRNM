// SPDX-License-Identifier: MIT
//
// Adds OpenTitan's assertions about resets, from sva/, to the state machine of the controller.
bind adc_ctrl_fsm adc_ctrl_fsm_sva_if resets (.*);
