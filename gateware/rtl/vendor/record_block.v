// One ERAM32K block as 2K x 16 with its own output register: rdata follows raddr by two clocks. Instantiated, as TD's
// inference never uses that register ("BRAM32K cannot support initial value") and left 32 a block in slices.
module record_block (
    input         clk,
    input         we,
    input  [10:0] waddr,
    input  [15:0] wdata,
    input  [10:0] raddr,
    output [15:0] rdata
);
    wire [15:0] doa;
    wire        unused = &{1'b0, doa};
    EG_PHY_BRAM32K #(.MODE("DP16K"), .DATA_WIDTH_A("16"), .DATA_WIDTH_B("16"), .REGMODE_A("NOREG"),
                     .REGMODE_B("OUTREG"), .WRITEMODE_A("NORMAL"), .WRITEMODE_B("NORMAL"), .SRMODE("ASYNC"),
                     .WEAMUX("1"), .CSBMUX("1"), .WEBMUX("0"), .OCEAMUX("1"), .OCEBMUX("1"), .RSTAMUX("0"),
                     .RSTBMUX("0"))
        ram (.doa(doa), .dia(wdata), .addra(waddr), .bytea(1'b0), .bytewea(1'b0), .csa(we), .wea(1'b1), .clka(clk),
             .rsta(1'b0), .ocea(1'b1), .dob(rdata), .dib(16'd0), .addrb(raddr), .byteb(1'b0), .byteweb(1'b0),
             .csb(1'b1), .web(1'b0), .clkb(clk), .rstb(1'b0), .oceb(1'b1));
endmodule
