// The front end's lines: attenuators, gain codes, coupling, bandwidth limits and the position PWMs
// (docs/gateware-design.md "Vertical scaling"). Shut or without a PLL lock they are at their safe levels, clock or not.
// The attenuators differ: what their relays make of an edge is open, so those two lines change on a deliberate write
// alone, never with lock or reset.
`include "fh_regs.vh"
module front_end #(
    parameter [23:0] REST_CLKS = 24'd12_500_000,    // 100 ms between two changes of the attenuator lines
    parameter [14:0] PWM_CLKS  = 15'd30_000         // stock's period: its position values are counts of it
) (
    input             clk,
    input             rst,
    input             alive,        // the PLL's lock, straight from it
    input             open,         // the lock's group for everything but the attenuators
    input             open_att,     // and the attenuators' own
    input             wr,
    input      [7:0]  wa,
    input      [15:0] wd,
    input      [7:0]  ra,
    output reg [15:0] rd,
    output reg [1:0]  pin_att,      // 1: attenuated (500 mV/div and up); bit 0 CH1, as all pairs here
    output     [5:0]  pin_gain,     // CH1's code in bits 2:0
    output     [1:0]  pin_dc,       // 1: DC coupled
    output     [1:0]  pin_bwl,      // 1: bandwidth limited
    output     [1:0]  pin_pos,
    output     [1:0]  gnd           // GND shows the position instead of samples (vertical.v)
);
    // Attenuators: a request waits until the last change is REST_CLKS old; the latest one counts
    reg [1:0]  want;
    reg [23:0] rest;
    wire       busy = want != pin_att;
    initial begin
        pin_att = 2'b00;
        want    = 2'b00;
        rest    = REST_CLKS;
    end
    always @(posedge clk) begin
        if (rest != 24'd0) rest <= rest - 24'd1;
        if (rst || !open_att) want <= pin_att;
        else begin
            if (wr && wa == `R_FE_ATT) want <= (want & ~wd[9:8]) | (wd[1:0] & wd[9:8]);
            if (busy && rest == 24'd0) begin
                pin_att <= want;
                rest    <= REST_CLKS;
            end
        end
    end

    // The other lines
    reg [13:0] lines;
    reg [15:0] pos1, pos2, run1, run2;
    reg [14:0] count;
    reg [1:0]  pwm;
    reg        live;
    initial begin
        lines = 14'd0;
        pos1  = 16'd0;
        pos2  = 16'd0;
        run1  = 16'd0;
        run2  = 16'd0;
        count = 15'd0;
        pwm   = 2'b00;
        live  = 1'b0;
    end
    always @(posedge clk or negedge alive)
        if (!alive) live <= 1'b0;
        else live <= open && !rst;
    always @(posedge clk) begin
        if (wr && open) case (wa)
            `R_FE_LINES: lines <= wd[13:0];
            `R_FE_POS1:  pos1  <= wd;
            `R_FE_POS2:  pos2  <= wd;
            default: ;
        endcase
        count <= count == PWM_CLKS - 15'd1 ? 15'd0 : count + 15'd1;
        if (count == PWM_CLKS - 15'd1) begin        // a period is never cut by a new value
            run1 <= pos1;
            run2 <= pos2;
        end
        pwm <= {{1'b0, count} < run2, {1'b0, count} < run1};
        case (ra)
            `R_FE_ATT:   rd <= {7'd0, busy, 6'd0, pin_att};
            `R_FE_LINES: rd <= {2'd0, lines};
            `R_FE_POS1:  rd <= pos1;
            `R_FE_POS2:  rd <= pos2;
            default:     rd <= 16'd0;
        endcase
        if (rst) begin
            lines <= 14'd0;
            pos1  <= 16'd0;
            pos2  <= 16'd0;
        end
    end
    assign pin_gain = live ? lines[5:0] : 6'd0;
    assign pin_dc   = live ? {lines[10], lines[8]} : 2'b00;
    assign pin_bwl  = live ? lines[13:12] : 2'b00;
    assign pin_pos  = live ? pwm : 2'b00;
    assign gnd      = {lines[11:10] == 2'd2, lines[9:8] == 2'd2};
endmodule
