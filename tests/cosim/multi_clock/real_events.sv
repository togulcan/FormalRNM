// SPDX-License-Identifier: MIT
// Clockless analog behaviour: a comparator output used as a clock and level-sensitive real events.
module real_events (
    input  real        vin,
    input  real        vth,
    input  logic       rst_n,
    output logic       comp,
    output logic [3:0] n_cross,
    output logic [3:0] n_change,
    output real        vheld,
    output real        vpeak
);
  assign comp = vin > vth;
  always @(posedge comp or negedge rst_n)
    if (!rst_n) begin
      n_cross <= 4'd0;
      vheld   <= 0.0;
    end else begin
      n_cross <= n_cross + 4'd1;
      vheld   <= vin - vth;
    end
  always @(vin or negedge rst_n)
    if (!rst_n) begin
      n_change <= 4'd0;
      vpeak    <= 0.0;
    end else begin
      n_change <= n_change + 4'd1;
      if (vin > vpeak) vpeak <= vin;
    end
endmodule
