// I2C's two lines for trig_uart.v (docs/gateware-i2c.md): SCL's comparator, spikes up to 5 clocks out of both, then what the
// decoder (src/decode/i2c.c) sees: START, STOP, and bytes by SCL's rises. go comes 8 clocks after what it tells of.
module trig_i2c (
    input               clk,
    input               rst,        // forget everything: a new setup
    input               sda,        // the line after its comparator, 1 while idle
    input signed  [7:0] s,          // SCL, one sample a clock
    input               inv,
    input         [7:0] level,      // SCL's own; hyst as SDA's
    input         [7:0] hyst,
    output              shift,      // a data bit: d
    output reg          d,
    output              ninth,      // the acknowledge's clock rises, with first
    output reg          first,      // the byte is the first since a START: the address
    output reg          nack,       // from the clock after ninth
    output reg          busy,       // since a START, no STOP; still the old one when go tells of a START
    output reg    [1:0] what,       // known 7 clocks ahead of go
    output reg          go
);
    localparam SETTLE = 2'd0, START = 2'd1, STOP = 2'd2, BYTE = 2'd3;
    localparam [2:0] SPIKE = 3'd5;                  // clocks a line must stay changed before it counts, less 1

    wire signed [9:0] gap = hyst == 8'd0 ? 10'sd1 : $signed({2'b00, hyst});
    wire signed [9:0] lev = {{2{level[7]}}, level};
    reg signed  [9:0] top, bot;
    reg signed  [7:0] x;
    reg               above, below, scl;
    wire signed [9:0] xx = {{2{x[7]}}, x};
    always @(posedge clk) begin
        x     <= s;
        top   <= lev + gap;
        bot   <= lev - gap;
        above <= xx >= top;
        below <= xx <= bot;
        scl   <= above ? !inv : below ? inv : scl;
    end

    reg  [2:0] nd, nc, left;
    reg        c, d1, c1;
    reg  [3:0] k;                                   // the byte's bits so far
    wire       settling = what == SETTLE && left != 3'd0;       // until both have stood still for 7 clocks no edge counts
    wire       turn = d != d1 && c && c1 && !settling;          // SDA moved while SCL was high
    wire       rise = c && !c1 && busy;
    assign     shift = rise && !k[3];
    assign     ninth = rise && k[3];
    initial begin
        {x, top, bot, above, below, nd, nc, left, k, first, nack, busy, what, go} = 0;
        {scl, c, d, c1, d1} = 5'h1F;
    end
    always @(posedge clk) begin
        nd <= nd + 3'd1;
        nc <= nc + 3'd1;
        if (sda == d || nd == SPIKE) nd <= 3'd0;
        if (scl == c || nc == SPIKE) nc <= 3'd0;
        if (nd == SPIKE) d <= sda;
        if (nc == SPIKE) c <= scl;
        {d1, c1} <= {d, c};

        // START and STOP count when SCL is still high 7 clocks on: lines that fall together give neither
        go <= left == 3'd1 && what != SETTLE && (c || what == BYTE);
        if (left != 3'd0) left <= left - 3'd1;
        if (settling && (sda != d || scl != c)) left <= 3'd7;
        if (!c && what != BYTE && what != SETTLE) left <= 3'd0;
        if (ninth) {left, what} <= {3'd7, BYTE};
        if (turn)  {left, what} <= {3'd7, d ? STOP : START};

        if (rise)  k <= k[3] ? 4'd0 : k + 4'd1;
        if (ninth) nack <= d;
        if (go) begin
            if (what != BYTE) k <= 4'd0;
            busy  <= what != STOP;
            first <= what == START;
        end
        if (rst) {left, what, go, busy, first, k, nd, nc} <= {3'd7, SETTLE, 13'd0};
    end
endmodule
