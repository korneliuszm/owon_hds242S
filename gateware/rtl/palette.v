// Pixel value to RGB565: 1 white and 2 black are fixed, 3-15 are the MCU's, 0 is the hole for the layer below. In LUT
// memory, cleared by a reset of 16 clocks or more (the top's has 65,536); what the FPGA's own layer uses in registers too.
`include "fh_regs.vh"
module palette (
    input             clk,
    input             rst,
    input             wr,
    input      [7:0]  wa,
    input      [15:0] wd,
    input      [7:0]  ra,
    output reg [15:0] rd,           // one clock after ra; 0 for other blocks' indexes
    input      [3:0]  value,
    output     [15:0] rgb,          // combinational
    input      [3:0]  value2,       // the screen read-back's
    output     [15:0] rgb2,
    output reg [15:0] c_ch1,        // the FPGA layer's colours, as stock: C2, C3, CD, C7
    output reg [15:0] c_ch2,
    output reg [15:0] c_dot,
    output reg [15:0] c_edge,
    output reg [15:0] c_ref         // CB, the MCU's violet: the reference slots
);
    reg [15:0] entry [0:15];           // 0-2 unused: a whole array keeps TD from tying off its reads
    reg [3:0]  slot;                    // a write, a clock on: its address decoded (timing)
    reg [15:0] data;
    reg        hit;
    wire [3:0] rslot = ra[3:0] + 4'd3;
    integer i;
    initial begin
        {slot, data, hit, c_ch1, c_ch2, c_dot, c_edge, c_ref} = 101'd0;
        for (i = 0; i < 16; i = i + 1) entry[i] = 16'h0000;
    end
    always @(posedge clk) begin
        rd <= ra >= `R_PALETTE && ra <= `R_PALETTE + 8'd12 ? entry[rslot] : ra == `R_PALETTE_DOTS ? c_dot : 16'd0;
        if (wr && wa == `R_PALETTE_DOTS) c_dot <= wd;
        {hit, slot, data} <= {wr && wa >= `R_PALETTE && wa <= `R_PALETTE + 8'd12, wa[3:0] + 4'd3, wd};
        if (hit) begin
            entry[slot] <= data;
            case (slot)
                4'd5:    c_ch1 <= data;
                4'd6:    c_ch2 <= data;
                4'd10:   c_edge <= data;
                4'd14:   c_ref <= data;
                default: ;
            endcase
        end
        if (rst) {hit, slot, data} <= {1'b1, slot + 4'd1, 16'h0000};
        if (rst) {c_ch1, c_ch2, c_dot, c_edge, c_ref} <= 80'd0;
    end
    wire [15:0] stored = entry[value];
    assign rgb = value == 4'd1 ? 16'hFFFF : value < 4'd3 ? 16'h0000 : stored;
    wire [15:0] stored2 = entry[value2];
    assign rgb2 = value2 == 4'd1 ? 16'hFFFF : value2 < 4'd3 ? 16'h0000 : stored2;
endmodule
