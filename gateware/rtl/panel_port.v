// The panel's reset line and the serial port to its setup registers, as stock has them, and which layers are shown.
// Owon's bootloader and our resident loader use these indexes on any gateware and know no lock.
`include "fh_regs.vh"
module panel_port #(
    parameter        RESET      = 1'b1,             // 0: the reset ball stays high, and select while idle (fh_board.vh)
    parameter [14:0] RESET_CLKS = 15'd19_250,       // 0.154 ms, stock's 1,000 pixel clocks (V8)
    parameter [8:0]  BIT_CLKS   = 9'd400,           // 312.5 kHz
    parameter [8:0]  LEAD_CLKS  = 9'd225            // from a write to its word: stock's 18 clocks of 10 MHz
) (
    input             clk,
    input             rst,
    input             live,         // low, clock or not: the outputs as stock's are after configuration
    input             wr,
    input      [7:0]  wa,
    input      [15:0] wd,
    input      [7:0]  ra,
    output reg [15:0] rd,
    output reg [1:0]  layers,       // bit 0: the MCU's frame, bit 1: the traces
    output reg        pin_reset,    // low resets; it rises by itself, as with stock
    output reg        pin_cs,       // low during a transfer
    output reg        pin_scl,      // rises in the middle of a bit; high between words, as the data
    output reg        pin_sda
);
    reg [14:0] wait_n;
    reg [8:0]  n;
    reg [4:0]  left;                // bits still to show, the present one included
    reg [15:0] bits, next;
    reg        waiting;
    reg        fall, up;            // n is the bit's last, the panel out of reset: registered, off the words' paths
    reg        last, half;          // wait_n is its last; n is in the bit's second half: registered too
    wire       rest = left == 5'd0 && !(waiting && up);   // a word waits while the panel is in reset
    initial begin
        layers = 2'b01;
        wait_n = 15'd0;
        n = BIT_CLKS - LEAD_CLKS;
        {fall, up, last, half} = 4'b0000;
        left = 5'd0;
        bits = 16'd0;
        next = 16'd0;
        waiting = 1'b0;
        {pin_reset, pin_cs, pin_scl, pin_sda} = {!RESET, !RESET, 2'b11};    // as stock's after configuration
    end
    always @(posedge clk) begin
        if (!up) wait_n <= wait_n + 15'd1;
        last <= wait_n == RESET_CLKS - 15'd1;
        up   <= up || last;
        half <= !fall && n >= (BIT_CLKS >> 1) - 9'd1;       // between words, where n is set, scl is high anyway
        fall <= n == BIT_CLKS - 9'd2;
        n <= rest ? BIT_CLKS - LEAD_CLKS : fall ? 9'd0 : n + 9'd1;    // a word right behind another: a bit between
        if (fall) begin
            if (left != 5'd0) begin
                left <= left - 5'd1;
                bits <= bits << 1;
            end else if (!rest) begin
                left    <= 5'd16;
                bits    <= next;
                waiting <= 1'b0;
            end
        end
        if (wr) case (wa)
            `R_LAYERS:      layers <= wd[1:0];
            `R_PANEL_RESET: {wait_n, last, up} <= 17'd0;
            `R_PANEL_SETUP: begin   // one may wait; a second one replaces it
                next    <= wd;
                waiting <= 1'b1;
            end
            default: ;
        endcase
        case (ra)
            `R_LAYERS:      rd <= {14'd0, layers};
            `R_PANEL_RESET: rd <= {15'd0, pin_reset};
            `R_PANEL_SETUP: rd <= {15'd0, waiting || left != 5'd0};
            default:        rd <= 16'd0;
        endcase
        if (rst) begin
            layers  <= 2'b01;
            {wait_n, last, up, fall, half} <= 19'd0;
            n       <= BIT_CLKS - LEAD_CLKS;
            left    <= 5'd0;
            waiting <= 1'b0;
        end
    end
    always @(posedge clk or negedge live)
        if (!live) {pin_reset, pin_cs, pin_scl, pin_sda} <= {!RESET, !RESET, 2'b11};
        else begin
            pin_reset <= up || !RESET;
            pin_cs    <= left == 5'd0;
            pin_scl   <= left == 5'd0 || half;
            pin_sda   <= left == 5'd0 || bits[15];
        end
endmodule
