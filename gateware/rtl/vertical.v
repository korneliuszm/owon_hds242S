// The samples' digital part of the vertical scale, as stock's gateware does it for each half of the ADC: plus an
// offset, clipped to +-CLIP, times TRIM / 1024 rounded down; with GND the position instead. Five clocks, the same for
// both halves. From reset on it passes samples unchanged.
`include "fh_regs.vh"
module vertical (
    input                    clk,
    input                    rst,
    input                    wr,
    input             [7:0]  wa,
    input             [15:0] wd,
    input             [7:0]  ra,
    output reg        [15:0] rd,
    input             [1:0]  gnd,
    input      signed [7:0]  in_a,
    input      signed [7:0]  in_b,
    output     signed [7:0]  out_a,
    output     signed [7:0]  out_b
);
    reg signed [11:0] trim_a, trim_b;
    reg        [15:0] offset, clip, pos;    // half B in the high byte
    initial begin
        trim_a = 12'sd1024;
        trim_b = 12'sd1024;
        offset = 16'd0;
        clip   = 16'h8080;
        pos    = 16'd0;
    end
    always @(posedge clk) begin
        if (wr) case (wa)
            `R_VRT_TRIM_A: trim_a <= wd[11:0];
            `R_VRT_TRIM_B: trim_b <= wd[11:0];
            `R_VRT_OFFSET: offset <= wd;
            `R_VRT_CLIP:   clip   <= wd;
            `R_VRT_POS:    pos    <= wd;
            default: ;
        endcase
        case (ra)
            `R_VRT_TRIM_A: rd <= {{4{trim_a[11]}}, trim_a};
            `R_VRT_TRIM_B: rd <= {{4{trim_b[11]}}, trim_b};
            `R_VRT_OFFSET: rd <= offset;
            `R_VRT_CLIP:   rd <= clip;
            `R_VRT_POS:    rd <= pos;
            default:       rd <= 16'd0;
        endcase
        if (rst) begin
            trim_a <= 12'sd1024;
            trim_b <= 12'sd1024;
            offset <= 16'd0;
            clip   <= 16'h8080;
            pos    <= 16'd0;
        end
    end
    vertical_half half_a (.clk(clk), .in(in_a), .offset(offset[7:0]), .clip(clip[7:0]), .trim(trim_a), .gnd(gnd[0]),
                          .pos(pos[7:0]), .out(out_a));
    vertical_half half_b (.clk(clk), .in(in_b), .offset(offset[15:8]), .clip(clip[15:8]), .trim(trim_b), .gnd(gnd[1]),
                          .pos(pos[15:8]), .out(out_b));
endmodule
