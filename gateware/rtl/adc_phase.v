// The ADC clock's phase against ours, in steps of 125 ps (64 to a period): the PLL is stepped the shorter way round
// until it is where ADC_PHASE asks. Kept through resets, as the PLL keeps it; only a reload starts again at 0. The PLL
// takes step on its own output 0 over local routing, so direction and step stay still for clocks around each edge.
`include "fh_regs.vh"
module adc_phase (
    input             clk,
    input             rst,
    input             open,         // the lock's ADC group: shut, the phase stays where it is
    input             wr,           // writes while unlocked
    input      [7:0]  wa,
    input      [5:0]  wd,
    input      [7:0]  ra,
    output reg [15:0] rd,
    output reg        step,
    output reg        earlier,
    input             step_done
);
    reg [5:0] want, now;
    reg [5:0] pause;                // clocks to wait after a step: the PLL needs three
    reg [1:0] held;                 // and how long step stays high
    reg       armed;
    wire [5:0] ahead = want - now;  // steps up the short way when below 32
    initial begin
        want = 6'd0;
        now = 6'd0;
        pause = 6'd0;
        held = 2'd0;
        armed = 1'b0;
        step = 1'b0;
        earlier = 1'b0;
    end
    always @(posedge clk) begin
        armed <= 1'b0;
        if (held != 2'd0) held <= held - 2'd1;
        else step <= 1'b0;
        if (pause != 6'd0) pause <= pause - 6'd1;
        else if (armed) begin           // a clock after the direction was set
            step  <= 1'b1;
            held  <= 2'd3;
            now   <= earlier ? now - 6'd1 : now + 6'd1;
            pause <= 6'd15;
        end else if (ahead != 6'd0 && step_done) begin
            earlier <= ahead[5];
            armed   <= 1'b1;
        end
        if (wr && wa == `R_ADC_PHASE) want <= wd;
        if (rst || !open) begin
            want  <= now;
            armed <= 1'b0;
        end
        rd <= ra == `R_ADC_PHASE ? {ahead != 6'd0, 9'd0, now} : 16'd0;
    end
endmodule
