// Simulation model of Anlogic's multi-boot port: counts the reloads the chip would do (rebootn low for 2.5 us or
// more) and the address it would load from. An address that moves within 100 ns of the fall or while low is a glitch.
`timescale 1ns/1ps
module EG_LOGIC_MBOOT #(parameter ADDR_SOURCE_SEL = "STATIC", parameter [7:0] STATIC_ADDR = 8'h00) (
    input       rebootn,
    input [7:0] dynamic_addr
);
    integer   reloads, glitches;
    reg [7:0] addr;
    realtime  fell, moved;
    initial begin
        reloads = 0;
        glitches = 0;
        addr = 8'h00;
        fell = -1;
        moved = -1000;
        #0 if (rebootn !== 1'b1) glitches = 1;  // must be high from configuration on
    end
    always @(dynamic_addr) begin
        moved = $realtime;
        if (rebootn === 1'b0) glitches = glitches + 1;
    end
    always @(negedge rebootn) begin
        fell = $realtime;
        if (fell - moved < 100.0) glitches = glitches + 1;
    end
    always @(posedge rebootn) if (fell >= 0) begin
        if ($realtime - fell >= 2500.0) begin
            reloads = reloads + 1;
            addr = ADDR_SOURCE_SEL == "DYNAMIC" ? dynamic_addr : STATIC_ADDR;
        end else glitches = glitches + 1;
    end
endmodule
