// The meter's two lines as stock's V8 image drives them: T14 from METER's bit 1, held as stock's pad register holds it;
// T13 a free-running 54 kHz let through by METER's bit 0 (docs/gateware-registers.md "The meter's lines").
`include "fh_regs.vh"
module meter_out (
    input             clk,
    input             alive,        // the PLL's lock: without it T13 is low, clock or not
    input             wr,
    input      [7:0]  wa,
    input      [1:0]  wd,
    input      [7:0]  ra,
    output reg [15:0] rd,
    output reg        pin_func,     // T14: METER bit 1
    output reg        pin_wave      // T13: 1,204 clocks high, then 1,111 low, while METER bit 0 is 1; else low
);
    localparam [11:0] HIGH = 12'd1204, PERIOD = 12'd2315;
    reg [11:0] n;
    reg        on;                  // METER bit 0
    initial begin
        n = 12'd0;
        {on, pin_func, pin_wave} = 3'b000;
    end
    // No reset but configuration, as stock's: meter.c knows nothing of ours, so its copy of METER stays true
    always @(posedge clk) begin
        n <= n == PERIOD - 12'd1 ? 12'd0 : n + 12'd1;
        if (wr && wa == `R_METER) {pin_func, on} <= wd;
        rd <= ra == `R_METER ? {14'd0, pin_func, on} : 16'd0;
    end
    // The phase is the counter's, not the write's. *Likely* U15's power drive: it must not stop high with the clock
    always @(posedge clk or negedge alive)
        if (!alive) pin_wave <= 1'b0;
        else pin_wave <= on && n < HIGH;
endmodule
