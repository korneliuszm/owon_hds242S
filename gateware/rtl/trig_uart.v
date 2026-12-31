`include "fh_regs.vh"
// A UART receiver for serial triggers (TRG_MODE kind 7, docs/gateware-registers.md "Serial triggers"). It runs on between
// captures, so a new one doesn't lose its place in the traffic; its pulse enters trigger.v as the generator's cycle does.
// With I2C it serves that bus too (setup bit 15, s then SDA): trig_i2c.v reads the lines, the rest is shared.
module trig_uart #(
    parameter [1:0] I2C = `FH_I2C   // 1: I2C too; 2: and a compare of the data byte before
) (
    input               clk,
    input               rst,        // forget everything: a new setup
    input signed  [7:0] s,          // one sample a clock
    input               inv,        // the line idles low
    input         [7:0] level,      // signed; the line is high from level + hyst up, low from level - hyst down
    input         [7:0] hyst,       // 0 counts as 1
    input        [15:0] setup,      // TRG_SERIAL
    input         [1:0] cond,       // data: 0 equal, 1 not equal, 2 greater, 3 less
    input        [31:0] bit_time,   // in 1/256 clock, at least 8 clocks
    input        [31:0] idle,       // the silence before a burst, in clocks from the last stop bit's middle
    input        [15:0] nth,        // the frame after that silence; 0: any
`ifdef FH_I2C_LINES
    input signed  [7:0] s2,         // I2C: SCL
    input         [7:0] level2,     // and its level
`endif
    output reg          hit
);
    localparam START = 3'd1, STOP = 3'd2, DATA = 3'd3, PARITY = 3'd4, FRAMING = 3'd5;
    wire [7:0] want   = setup[7:0];
    wire [2:0] what   = setup[10:8];
    wire [1:0] nbits  = setup[12:11];       // 5 and this many
    wire       par    = setup[13], odd = setup[14];
    wire       i2c    = I2C != 2'd0 && setup[15];
    // I2C: bit_time and idle hold bytes and masks (a mask's 0 bits don't matter), bits 14:13 the acknowledge wanted
    wire [7:0] addr = bit_time[7:0], addr_mask = bit_time[15:8], mask = bit_time[23:16], prior = idle[7:0], prior_mask = idle[15:8];
    localparam REPEATED = 3'd3, ADDRESS = 3'd4, BYTE = 3'd5;    // I2C's types, and 1, 2; 6 any byte

    // The line, 1 while idle
    wire signed [9:0] gap = hyst == 8'd0 ? 10'sd1 : $signed({2'b00, hyst});
    wire signed [9:0] lev = {{2{level[7]}}, level};
    reg signed  [9:0] top, bot;
    reg signed  [7:0] x;
    reg               above, below, line;
    wire signed [9:0] xx = {{2{x[7]}}, x};
    always @(posedge clk) begin
        x     <= s;
        top   <= lev + gap;
        bot   <= lev - gap;
        above <= xx >= top;
        below <= xx <= bot;
        line  <= above ? !inv : below ? inv : line;
    end

    // Bit times: tick comes half a bit after the start's edge, then every bit; between frames, every bit too
    localparam WAIT = 3'd0, IDLE = 3'd1, BEGIN = 3'd2, BITS = 3'd3, CHECK = 3'd4, ENDS = 3'd5;
    reg  [2:0]  st;
    reg  [23:0] cnt, per;
    reg  [7:0]  fr;
    reg         tick;
    wire [8:0]  fs = {1'b0, fr} + {1'b0, bit_time[7:0]};
    wire        edge_ = st == IDLE && !line;
    wire        quiet = st == WAIT && line;         // the line is back up: silence begins

    // In step: 12 bits of silence, or 16 frames in a row with their stop bits. Until then nothing counts
    reg         synced;
    reg  [3:0]  good, high;

    reg  [2:0]  k;                                  // bits still to come after this one
    reg  [7:0]  sh, val;
    reg         ones, eq, less, wrong;
    reg         began, began1, ended, ok;           // a frame's start is sure; its stop bit was read, and high
    reg  [31:0] still;                              // of the silence, still to come
    reg         silent, counting;                   // it is over; a burst's first silence has been
    reg  [15:0] frame;
    reg         right;                              // the frame that counts
    reg         match, start_hit, end_hit, end1;    // both kinds of hit 7 clocks after their bit's middle

    wire        shift, d, ninth, first, nack, busy, go;
    wire [1:0]  bus;                                // trig_i2c.v's what
    wire        i_hit;
    wire        compared = cond == 2'd0 ? eq : cond == 2'd1 ? !eq : cond == 2'd2 ? !eq && !less : less;
    generate
        if (I2C != 2'd0) begin : lines
            reg am, am_c, pm, pm_c, fits;           // the address fits, the byte before does; all of it does
            assign i_hit = go && fits;
`ifdef FH_I2C_LINES                             // else TD warns of inputs without a load
            trig_i2c i2c_i (.clk(clk), .rst(rst || !i2c), .sda(line), .s(s2), .inv(inv), .level(level2), .hyst(hyst),
                            .shift(shift), .d(d), .ninth(ninth), .first(first), .nack(nack), .busy(busy), .what(bus), .go(go));
`endif
            initial {am, am_c, pm, pm_c, fits} = 5'b00110;
            always @(posedge clk) begin
                am_c <= ((sh ^ addr) & addr_mask) == 8'd0;
                pm_c <= I2C != 2'd2 || prior_mask == 8'd0 || (!first && ((sh ^ prior) & prior_mask) == 8'd0);
                if (ninth && first) am <= am_c;
                if (go) pm <= pm_c;                 // after this byte's own hit
                case (bus)
                    2'd1:    fits <= what == START || (what == REPEATED && busy);
                    2'd2:    fits <= what == STOP;
                    default: fits <= what[2] && am && !(nack ? setup[13] : setup[14]) &&
                                     (what == ADDRESS ? first : what != BYTE || (!first && compared && right && pm));
                endcase
            end
        end else begin : no_lines
            assign {i_hit, shift, d, ninth, first, nack, busy, bus, go} = 10'd0;
            wire unused_bit = setup[15];    // alone: in the line below TD would warn of it
            wire unused = &{1'b0, addr, addr_mask, mask, prior, prior_mask, REPEATED, ADDRESS, BYTE, nack,
                            busy};
        end
    endgenerate

    initial begin
        {hit, x, top, bot, above, below, st, cnt, per, fr, tick, synced, good, high, k, sh, val} = 0;
        {ones, eq, less, wrong, began, began1, ended, ok, still, silent, counting, frame, right, start_hit, end_hit, end1} = 0;
        line = 1;
    end
    always @(*)
        case (what)
            STOP:    match = ok;
            DATA:    match = ok && compared;
            PARITY:  match = wrong;
            FRAMING: match = !ok;
            default: match = 1'b0;
        endcase
    always @(posedge clk) begin
        per  <= bit_time[31:8] + {23'd0, fs[8]};
        cnt  <= cnt - 24'd1;
        tick <= cnt == 24'd2 && !edge_ && !quiet;
        if (tick) begin
            cnt <= per;
            fr  <= fs[7:0];
        end
        if (edge_) begin
            cnt <= {1'b0, bit_time[31:9]};
            fr  <= bit_time[8:1];
        end
        if (quiet) cnt <= bit_time[31:8];

        began <= 1'b0;
        ended <= 1'b0;
        case (st)
            WAIT: if (line) st <= IDLE;
            IDLE: begin
                if (!line) st <= BEGIN;
                if (tick) high <= high + 4'd1;
                if (tick && high == 4'd11) synced <= 1'b1;
            end
            BEGIN: if (tick) begin
                st    <= line ? IDLE : BITS;                // a spike is no start; the silence runs on
                began <= !line;
                k     <= {1'b1, nbits};
                ones  <= 1'b0;
            end
            BITS: if (tick) begin
                sh   <= {line, sh[7:1]};
                ones <= ones ^ line;
                k    <= k - 3'd1;
                if (k == 3'd0) st <= par ? CHECK : ENDS;
            end
            CHECK: if (tick) begin
                ones <= ones ^ line;
                st   <= ENDS;
            end
            default: if (tick) begin
                st    <= line ? IDLE : WAIT;                // low: a break, or out of step. High: a start may come at once
                ended <= 1'b1;
                ok    <= line;
                high  <= 4'd0;
                good  <= line ? good + 4'd1 : 4'd0;
                if (line && good == 4'd15) synced <= 1'b1;
            end
        endcase

        // The silence before a burst: a frame begins it again
        silent <= 1'b0;
        if (st == IDLE) begin
            if (still != 32'd0) still <= still - 32'd1;
            silent <= still == 32'd1;
        end else if (st != BEGIN) still <= idle == 32'd0 ? 32'd1 : idle;
        if ((i2c ? ninth && !first : began) && frame != 16'hFFFF) frame <= frame + 16'd1;
        if (i2c ? go && bus == 2'd1 : silent) {counting, frame} <= {1'b1, 16'd0};
        if (shift) sh <= {sh[6:0], d};              // I2C's bits come the highest first
        right <= nth == 16'd0 || (counting && frame == nth);

        // What a frame held is settled bits before its end, and the frame's number with it
        val    <= (sh >> (3'd3 - {1'b0, nbits})) & (i2c ? mask : 8'hFF);
        eq     <= val == want;
        less   <= val < want;
        wrong  <= par && ones != odd;
        began1 <= began;
        hit    <= i2c ? i_hit : synced && right && (what == START ? start_hit : end_hit);
        start_hit <= began1;
        end1    <= ended && match;
        end_hit <= end1;
        if (rst) begin
            {st, high, good, synced, counting, frame, hit, began, began1, start_hit, ended, end1, end_hit} <= 0;
        end
        if (i2c) st <= WAIT;
    end
endmodule
