// Simulation model of Anlogic's 32 Kbit block RAM as record_block.v uses it: port A writes 16 bits, port B reads them,
// with or without its output register. A read of the word being written gives neither the old nor the new one, as what
// the block gives isn't known. Other modes stop the run.
// The name and the parameters are the vendor's, those this model has no use for too
/* verilator lint_off DECLFILENAME */
/* verilator lint_off UNUSEDPARAM */
module EG_PHY_BRAM32K #(
    parameter MODE = "DP16K", parameter DATA_WIDTH_A = "16", parameter DATA_WIDTH_B = "16",
    parameter REGMODE_A = "NOREG", parameter REGMODE_B = "NOREG", parameter WRITEMODE_A = "NORMAL",
    parameter WRITEMODE_B = "NORMAL", parameter SRMODE = "SYNC", parameter CSBMUX = "SIG", parameter WEAMUX = "SIG",
    parameter WEBMUX = "SIG", parameter OCEAMUX = "SIG", parameter OCEBMUX = "SIG", parameter RSTAMUX = "SIG",
    parameter RSTBMUX = "SIG"
) (
    output [15:0] doa,
    output [15:0] dob,
    input  [15:0] dia,
    input  [15:0] dib,
    input  [10:0] addra,
    input  [10:0] addrb,
    input         bytea,
    input         bytewea,
    input         byteb,
    input         byteweb,
    input         csa,
    input         wea,
    input         csb,
    input         web,
    input         clka,
    input         rsta,
    input         clkb,
    input         rstb,
    input         ocea,
    input         oceb
);
    reg [15:0] mem [0:2047];
    reg [15:0] q, r;
    function [15:0] wrong(input [15:0] was, input [15:0] now);      // unlike both
        wrong = was == ~now ? {was[15:8], now[7:0]} : ~now;
    endfunction
    initial begin
        if (MODE != "DP16K" || DATA_WIDTH_A != "16" || DATA_WIDTH_B != "16" || WRITEMODE_A != "NORMAL") begin
            $display("EG_PHY_BRAM32K: a mode this model lacks");
            $finish;
        end
        {q, r} = 32'd0;
    end
    assign doa = 16'd0;
    assign dob = REGMODE_B == "OUTREG" ? r : q;
    always @(posedge clka) if (csa && wea) mem[addra] <= dia;
    always @(posedge clkb) begin
        if (csb && !web) q <= csa && wea && addra == addrb ? wrong(mem[addrb], dia) : mem[addrb];
        if (oceb) r <= q;
    end
    wire unused = &{1'b0, dib, bytea, bytewea, byteb, byteweb, rsta, rstb, ocea};
endmodule
/* verilator lint_on UNUSEDPARAM */
/* verilator lint_on DECLFILENAME */
