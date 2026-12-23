// SPDX-License-Identifier: MIT
// Clocked integrator whose comparator toggles a phase register, which clocks a pulse counter.
module hysteresis_oscillator (
    input  logic       clk,
    input  logic       rst_n,
    input  real        slope,
    output real        vramp,
    output logic       phase,
    output logic       above,
    output logic [3:0] n_pulse,
    output real        vsample
);
  always_ff @(posedge clk or negedge rst_n)
    if (!rst_n) vramp <= 0.0;
    else vramp <= phase ? vramp - 0.5 : vramp + 0.5 + slope * slope * 0.125;
  assign above = (vramp > 1.0);
  always_ff @(negedge clk or negedge rst_n)
    if (!rst_n) phase <= 1'b0;
    else if (above) phase <= 1'b1;
    else if (vramp <= 0.0) phase <= 1'b0;
  always_ff @(posedge above or negedge rst_n)
    if (!rst_n) begin
      n_pulse <= 4'd0;
      vsample <= 0.0;
    end else begin
      n_pulse <= n_pulse + 4'd1;
      vsample <= vramp;
    end
endmodule
