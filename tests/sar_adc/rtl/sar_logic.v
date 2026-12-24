// SAR control logic: synthesizable Verilog-2005 (reused in step 4 for synthesis).
//
// One conversion = SAMPLE_CYCLES of tracking + N bit cycles + 1 output cycle.
// With start held high the converter runs back to back: SAMPLE_CYCLES = 3, N = 8
// and a 12 MHz clock give 12 cycles = 1 us per sample -> 1 MS/s, as in the
// timing budget of model/budget.py.
//
// The comparator decides on the FALLING clock edge (comp_clk = ~clk at the top
// level); this logic reads comp on the next RISING edge.
module sar_logic #(
    parameter N             = 8,
    parameter SAMPLE_CYCLES = 3
) (
    input  wire         clk,
    input  wire         rst_n,      // active-low reset
    input  wire         start,      // start one conversion
    input  wire         comp,       // 1 = input above DAC voltage
    output reg          sample,     // 1 = sampling switch closed (track)
    output reg  [N-1:0] dac_bits,   // trial code to the capacitor DAC, MSB = bit N-1
    output reg  [N-1:0] code,       // result, valid when done = 1
    output reg          done        // one-cycle pulse when code is valid
);
    localparam IDLE = 2'd0, SAMPLE = 2'd1, CONVERT = 2'd2, OUTPUT = 2'd3;
    localparam IW = (N > 1) ? $clog2(N) : 1;
    localparam CW = (SAMPLE_CYCLES > 1) ? $clog2(SAMPLE_CYCLES) : 1;
    localparam integer MSB = N - 1;

    reg [1:0]    state;
    reg [IW-1:0] idx;       // bit being decided
    reg [CW-1:0] count;     // sampling cycle counter

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            state    <= IDLE;
            sample   <= 1'b0;
            dac_bits <= {N{1'b0}};
            code     <= {N{1'b0}};
            done     <= 1'b0;
            idx      <= {IW{1'b0}};
            count    <= {CW{1'b0}};
        end else begin
            done <= 1'b0;
            case (state)
                IDLE: if (start) begin
                    sample   <= 1'b1;               // start tracking the input
                    dac_bits <= {N{1'b0}};
                    count    <= {CW{1'b0}};
                    state    <= SAMPLE;
                end
                SAMPLE: begin
                    if (count == SAMPLE_CYCLES - 1) begin
                        sample      <= 1'b0;        // hold
                        dac_bits    <= {N{1'b0}};
                        dac_bits[N-1] <= 1'b1;      // first guess: MSB
                        idx         <= MSB[IW-1:0];
                        state       <= CONVERT;
                    end else
                        count <= count + 1'b1;
                end
                CONVERT: begin
                    if (!comp) dac_bits[idx] <= 1'b0;   // guess too high: clear
                    if (idx == 0)
                        state <= OUTPUT;
                    else begin
                        dac_bits[idx - 1] <= 1'b1;      // next guess
                        idx <= idx - 1'b1;
                    end
                end
                OUTPUT: begin
                    code  <= dac_bits;
                    done  <= 1'b1;
                    if (start) begin                // back to back: sample again now
                        sample <= 1'b1;
                        count  <= {CW{1'b0}};
                        state  <= SAMPLE;
                    end else
                        state <= IDLE;
                end
            endcase
        end
    end
endmodule
