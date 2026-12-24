// Complete SAR ADC: digital SAR logic (sar_logic.v) + analog real-number model
// (sar_analog_rnm.sv). The comparator decides on the falling clock edge.
`timescale 1ns/1ps
module sar_adc_top #(
    parameter int  N             = 8,
    parameter int  SAMPLE_CYCLES = 3,
    parameter real VREF          = 1.2,
    parameter real OFFSET        = 0.0,
    parameter real NOISE         = 0.0
) (
    input  logic         clk,
    input  logic         rst_n,
    input  logic         start,
    input  real          vin,
    output logic [N-1:0] code,
    output logic         done
);
    logic         sample, comp;
    logic [N-1:0] dac_bits;

    sar_logic #(.N(N), .SAMPLE_CYCLES(SAMPLE_CYCLES)) logic_i (
        .clk(clk), .rst_n(rst_n), .start(start), .comp(comp),
        .sample(sample), .dac_bits(dac_bits), .code(code), .done(done)
    );

    sar_analog_rnm #(.N(N), .VREF(VREF), .OFFSET(OFFSET), .NOISE(NOISE)) analog_i (
        .vin(vin), .sample(sample), .comp_clk(~clk), .dac_bits(dac_bits), .comp_out(comp)
    );
endmodule
