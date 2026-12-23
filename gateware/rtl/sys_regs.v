// Identity, status, scratch, the requests to reload the FPGA from its flash and to reset the design, and the lock on
// everything that drives
// hardware: only firmware made for this version of the map has the key.
`include "fh_regs.vh"
module sys_regs #(
    parameter [15:0] VERSION = 16'h0001,
    parameter [31:0] BUILD   = 32'h0
) (
    input             clk,
    input             rst,
    input             wr,
    input      [7:0]  wa,
    input      [15:0] wd,
    input      [7:0]  ra,
    output reg [15:0] rd,           // one clock after ra; 0 for other blocks' indexes
    input             pll_lock,
    output reg        unlocked,
    output reg [4:1]  open,         // groups opened one by one: 1 ADC, 2 front end, 3 attenuators, 4 generator
    output reg        restart,      // one pulse: the top's reset again, as after a lost lock
    output reg        reboot,       // one pulse
    output reg [7:0]  reboot_addr   // bits 23:16 of the image's place in the flash
);
    reg [15:0] scratch;
    initial begin
        reboot_addr = 8'h0D;
        restart     = 1'b0;
        unlocked    = 1'b0;
        open        = 4'b0000;
    end
    always @(posedge clk) begin
        reboot <= wr && wa == `R_REBOOT_KEY && wd == `FH_REBOOT_KEY;
        restart <= wr && unlocked && wa == `R_RESET_KEY && wd == `FH_RESET_KEY;
        if (wr && wa == `R_UNLOCK) unlocked <= wd == {`FH_UNLOCK_HIGH, VERSION[7:0]};
        if (!unlocked) open <= 4'b0000;
        else if (wr && wa == `R_OPEN) open <= wd[4:1];
        if (wr && wa == `R_SCRATCH) scratch <= wd;
        if (wr && wa == `R_REBOOT_ADDR) reboot_addr <= wd[7:0];
        case (ra)
            `R_ID0:         rd <= 16'h4648;  // "FH"
            `R_ID1:         rd <= 16'h4453;  // "DS"
            `R_VERSION:     rd <= VERSION;
            `R_BUILD0:      rd <= BUILD[15:0];
            `R_BUILD1:      rd <= BUILD[31:16];
            `R_STATUS:      rd <= {14'd0, unlocked, pll_lock};
            `R_SCRATCH:     rd <= scratch;
            `R_REBOOT_ADDR: rd <= {8'd0, reboot_addr};
            `R_UNLOCK:      rd <= {15'd0, unlocked};
            `R_OPEN:        rd <= {11'd0, open, 1'b0};
            `R_FEATURES:    rd <= `FH_FEATURES;
            `R_READY:       rd <= {15'd0, !rst};  // writes in reset are lost
            default:        rd <= 16'd0;
        endcase
        if (rst) begin
            scratch     <= 16'd0;
            unlocked    <= 1'b0;
            open        <= 4'b0000;
            reboot      <= 1'b0;
            restart     <= 1'b0;
            reboot_addr <= 8'h0D;            // the golden image in the dual-boot layout (docs/gateware.md)
        end
    end
endmodule
