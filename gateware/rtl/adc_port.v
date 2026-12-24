// The ADC's clocks, off until the MCU turns them on, and its two data bytes, each taken on our rising or falling edge.
// Interleaved, half B's clock runs half a period late: b is 4 ns after a. Which edge and phase are clear is per unit.
// The routing lines (J4, G3) send one channel to both halves, as stock's do; low whenever the group isn't at work.
`include "fh_regs.vh"
module adc_port (
    input             clk,
    input             rst,
    input             alive,        // the PLL's lock, straight from it
    input             open,         // the lock's ADC group: shut, the clocks stop
    input             wr,
    input             wr_hw,        // writes while unlocked
    input      [7:0]  wa,
    input      [6:0]  wd,
    input      [7:0]  ra,
    output reg [15:0] rd,
    input      [7:0]  a_rise,       // from the pads' DDR registers
    input      [7:0]  a_fall,
    input      [7:0]  b_rise,
    input      [7:0]  b_fall,
    output reg        clk_on,       // half A's clock, and half B's in step with it
    output reg        clk_late,     // half B's clock half a period late instead
    output reg [1:0]  pin_route,    // bit 0 (J4) CH2 to both halves, bit 1 (G3) CH1; never both
    output reg signed [7:0] s_a,
    output reg signed [7:0] s_b
);
    reg [7:0]  a1, a2, b1;
    reg [1:0]  fall;
    reg        a_later;             // half A's sample a clock later, should b come 4 ns before it
    reg        binary, test;
    wire [7:0] a_now = a_later ? a2 : a1;
    reg [15:0] count;
    initial {fall, clk_late, clk_on, pin_route, a_later} = 7'd0;    // clocks off, lines low from configuration on
    always @(posedge clk or negedge alive)
        if (!alive) pin_route <= 2'b00;
        else if (rst || !open) pin_route <= 2'b00;
        else if (wr_hw && wa == `R_ADC_CLOCK) pin_route <= &wd[5:4] ? 2'b00 : wd[5:4];
    always @(posedge clk) begin
        a1 <= fall[0] ? a_fall : a_rise;
        b1 <= fall[1] ? b_fall : b_rise;
        a2 <= a1;
        count <= count + 16'd1;     // the test pattern: {b, a} counts clocks
        s_a <= test ? count[7:0] : {a_now[7] ^ binary, a_now[6:0]};
        s_b <= test ? count[15:8] : {b1[7] ^ binary, b1[6:0]};
        if (wr_hw && wa == `R_ADC_CLOCK) begin     // late is taken only while the clocks are off
            {a_later, fall, clk_on} <= {wd[6], wd[3:2], wd[0]};
            if (!clk_on && open) clk_late <= wd[1];
        end
        if (wr && wa == `R_ADC_DATA) {test, binary} <= wd[1:0];
        rd <= ra == `R_ADC_CLOCK ? {9'd0, a_later, pin_route, fall, clk_late, clk_on} :
              ra == `R_ADC_DATA ? {14'd0, test, binary} :
              ra == `R_ADC_LIVE ? {s_b, s_a} : 16'd0;
        if (rst || !open) {a_later, fall, clk_on} <= 4'd0;  // late changes only with the clocks off: kept
        if (rst) clk_late <= 1'b0;
        if (rst) begin
            {test, binary} <= 2'b00;
            count <= 16'd0;
        end
    end
endmodule
