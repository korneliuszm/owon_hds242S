// A reciprocal frequency counter on one lane's live samples: a rise at or above the level after a sample at or below
// it less gap, as the trigger's; in each gate the rises after the first and the clocks from the first to the last.
module freq (
    input                    clk,
    input                    rst,
    input      signed [7:0]  s,
    input      signed [7:0]  level,     // ADC counts, as TRG_LEVEL
    input             [7:0]  gap,       // counts below it that arm the next rise
    input                    gate_end,  // one clock: the gate ends, and the next begins in this clock
    output reg        [15:0] seq,
    output reg        [31:0] edges,
    output            [33:0] clocks
);
    localparam [1:0] UNK = 2'd0, LOW = 2'd1, HIGH = 2'd2;
    reg  signed [7:0]  s1;
    reg  signed [9:0]  lv, lo;              // the levels, a clock on
    reg                up, dn, seen;
    reg         [1:0]  cs;
    reg         [31:0] cnt;
    reg         [33:0] span;                // clocks since the gate's first rise
    reg         [33:0] cap [0:15];          // as of the last one: this gate's at bank, the one before's beside it
    reg                bank, any, some;     // any: there is one in this gate; some: in the gate before
    integer            i;
    assign clocks = some ? cap[{3'd0, !bank}] : 34'd0;
    wire               rise = cs == LOW && up;
    initial begin
        {s1, lv, lo, up, dn, seen, cs, cnt, span, seq, edges} = {8'd0, 20'd0, 3'd0, UNK, 32'd0, 34'd0, 48'd0};
        {bank, any, some} = 3'd0;
        for (i = 0; i < 16; i = i + 1) cap[i] = 34'd0;
    end
    always @(posedge clk) begin
        s1 <= s;
        lv <= {{2{level[7]}}, level};
        lo <= {{2{level[7]}}, level} - {2'd0, gap};
        up <= $signed({{2{s1[7]}}, s1}) >= lv;
        dn <= $signed({{2{s1[7]}}, s1}) <= lo;
        cs <= cs == HIGH ? (dn ? LOW : HIGH) : cs == LOW ? (up ? HIGH : LOW) : dn ? LOW : up ? HIGH : UNK;
        span <= rise && (!seen || gate_end) ? 34'd1 : span + 34'd1;
        if (gate_end) begin
            {seq, edges, some, bank} <= {seq + 16'd1, cnt, any, !bank};
            {seen, cnt, any} <= {rise, 33'd0};
        end else if (rise) begin
            if (seen) {cnt, any} <= {cnt + 32'd1, 1'b1};
            seen <= 1'b1;
        end
        if (rise && seen && !gate_end) cap[{3'd0, bank}] <= span;
        if (rst) {cs, seen, seq, edges, cnt, span, bank, any, some} <= {UNK, 1'b0, 48'd0, 32'd0, 34'd0, 3'd0};
    end
endmodule
