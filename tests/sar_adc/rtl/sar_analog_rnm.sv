// Real-number model (RNM) of the analog half of the SAR ADC:
// sample-and-hold, binary capacitor DAC and comparator.
// Matches model/sar_adc.py: single ended, 0 to VREF, caps 128..1 + 1 dummy.
`timescale 1ns/1ps
module sar_analog_rnm #(
    parameter int  N      = 8,
    parameter real VREF   = 1.2,
    parameter real OFFSET = 0.0,     // comparator offset (V)
    parameter real NOISE  = 0.0      // comparator input noise (V rms)
) (
    input  real          vin,        // analog input
    input  logic         sample,     // 1 = track vin, falling edge = hold
    input  logic         comp_clk,   // comparator decides on the rising edge
    input  logic [N-1:0] dac_bits,   // from the SAR logic, MSB first
    output logic         comp_out    // 1 = input above DAC voltage (keep the bit)
);
    real caps [0:N];                 // caps[0] = MSB ... caps[N-1] = LSB, caps[N] = dummy
    real c_total, v_hold, v_dac;
    integer seed = 1;

    initial begin
        for (int i = 0; i < N; i++) caps[i] = 2.0 ** (N - 1 - i);
        caps[N] = 1.0;
        comp_out = 1'b0;
        v_hold   = 0.0;
    end

    // Total capacitance (recomputed so a testbench can overwrite caps[] for mismatch)
    function automatic real total();
        real s = 0.0;
        for (int i = 0; i <= N; i++) s += caps[i];
        return s;
    endfunction

    // DAC voltage: VREF times the fraction of capacitance switched to VREF
    function automatic real dac_voltage(input logic [N-1:0] bits);
        real on = 0.0;
        for (int i = 0; i < N; i++)
            if (bits[N - 1 - i]) on += caps[i];   // bits[N-1] is the MSB
        return VREF * on / total();
    endfunction

    // Track and hold
    always @(negedge sample) v_hold = vin;

    // Comparator with offset and Gaussian noise
    always @(posedge comp_clk) begin
        real n;
        v_dac = dac_voltage(dac_bits);
        n = NOISE * $dist_normal(seed, 0, 1000000) / 1.0e6;
        comp_out <= (v_hold + OFFSET + n >= v_dac);
    end
endmodule
