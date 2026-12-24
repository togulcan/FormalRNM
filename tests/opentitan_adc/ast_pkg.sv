// SPDX-License-Identifier: MIT
// Stands in for OpenTitan's ast_pkg, which depends on the whole chip. Only the types that the ADC
// (awire_t) and its controller (adc_ast_*_t) use.
package ast_pkg;
  typedef real awire_t;

  typedef struct packed {
    logic [1:0] channel_sel;
    logic       pd;
  } adc_ast_req_t;

  typedef struct packed {
    logic [9:0] data;
    logic       data_valid;
  } adc_ast_rsp_t;
endpackage
