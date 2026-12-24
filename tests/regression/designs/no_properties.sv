// SPDX-License-Identifier: MIT
// A design without any property: checking it establishes nothing.
module no_properties (
    input  real  vin,
    output logic over
);
  assign over = vin > 1.0;
endmodule
