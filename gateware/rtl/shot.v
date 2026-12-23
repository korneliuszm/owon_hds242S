// The composed screen read back as stock's screenshot (A0-A5), without a buffer (no block RAM is left): from SHOT_ADDR
// on, each pixel is made from the frame store, palette and trace layer as the panel gets it, the next one ahead.
`include "fh_regs.vh"
module shot (
    input             clk,
    input             rst,
    input             wr,
    input      [7:0]  wa,
    input      [15:0] wd,
    input      [7:0]  ra,
    input             rd_end,
    output reg [15:0] rd,
    output reg        on,               // the frame store's MCU port is ours, and no trace pass starts
    input             mcu_on,           // LAYERS bit 0: the MCU's frame shown
    output reg [14:0] f_addr,           // the frame store: f_rdata 3 clocks after f_addr, more if the panel reads
    input      [15:0] f_rdata,
    output reg [3:0]  value,            // the palette: rgb for value, at once
    input      [15:0] rgb,
    output reg [8:0]  sx,               // the trace layer: below within 9 clocks after sx, sy move
    output reg [7:0]  sy,
    input      [15:0] below
);
    localparam [2:0] IDLE = 3'd0, WALK_Y = 3'd1, WALK_X = 3'd2, MAKE = 3'd3, HELD = 3'd4;
    reg [2:0]  st;
    reg [3:0]  n;
    reg [16:0] addr, rem;
    reg        ready;                   // cur holds the pixel asked for next, nxt the one after it
    reg [15:0] cur, nxt;
    // Stock's order: the low byte holds the left pair, the high nibble the left pixel
    reg [15:0] pixel;
    always @(posedge clk) begin         // both settled for some clocks: registers on the way, for timing
        value <= sx[1:0] == 2'd0 ? f_rdata[7:4] : sx[1:0] == 2'd1 ? f_rdata[3:0] :
                 sx[1:0] == 2'd2 ? f_rdata[15:12] : f_rdata[11:8];
        pixel <= value == 4'd0 || !mcu_on ? below : rgb;
    end
    initial {value, pixel} = 20'd0;
    initial {st, n, addr, rem, ready, cur, nxt, on, f_addr, sx, sy, rd} = {7'd0, 34'd0, 1'b0, 32'd0, 1'b0, 15'd0,
                                                                           17'd0, 16'd0};
    task step;                          // the next pixel along the rows
        begin
            sx <= sx == 9'd319 ? 9'd0 : sx + 9'd1;
            if (sx == 9'd319) sy <= sy == 8'd239 ? 8'd0 : sy + 8'd1;
            {st, n} <= {MAKE, 4'd0};
        end
    endtask
    always @(posedge clk) begin
        f_addr <= {1'b0, sy, 6'd0} + {3'd0, sy, 4'd0} + {8'd0, sx[8:2]};
        case (st)
            // trace_pixel.v's graticule counts need columns and rows reached in single steps from their restart (10, 19)
            WALK_Y: if (rem >= 17'd320) begin
                rem <= rem - 17'd320;
                sy  <= sy + 8'd1;
            end else st <= WALK_X;
            WALK_X: if (sx != rem[8:0]) sx <= sx + 9'd1;
                    else {st, n} <= {MAKE, 4'd0};
            MAKE: if (n != 4'd10) n <= n + 4'd1;     // the column port may go to the panel twice
                  else if (!ready) begin
                      {cur, ready} <= {pixel, 1'b1};
                      step;
                  end else {nxt, st} <= {pixel, HELD};
            default: ;
        endcase
        if (rd_end && ra == `R_SHOT_DATA && st == HELD) begin
            cur <= nxt;
            step;
        end
        if (wr) case (wa)
            `R_SHOT_ON: begin
                on <= wd[0];
                if (!wd[0]) {st, ready} <= {IDLE, 1'b0};
            end
            `R_LCD_WRITE: {on, st, ready} <= 5'd0;  // drawing a frame ends it (an MCU restarted mid-read)
            `R_SHOT_ADDR0: addr[15:0] <= wd;
            `R_SHOT_ADDR1: addr[16] <= wd[0];
            `R_SHOT_LOAD: if (wd[0] && on) begin
                {st, rem, sx, sy, ready} <= {WALK_Y, addr, 9'd0, 8'd0, 1'b0};
            end
            default: ;
        endcase
        case (ra)
            `R_SHOT_ON:    rd <= {15'd0, on};
            `R_SHOT_ADDR0: rd <= addr[15:0];
            `R_SHOT_ADDR1: rd <= {15'd0, addr[16]};
            `R_SHOT_LOAD:  rd <= {15'd0, st != IDLE && !ready};
            `R_SHOT_READY: rd <= {15'd0, ready};
            `R_SHOT_DATA:  rd <= cur;
            default:       rd <= 16'd0;
        endcase
        if (rst) {on, st, ready} <= 5'd0;
    end
endmodule
