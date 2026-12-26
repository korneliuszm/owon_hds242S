// Where the trigger sits past the start of its word, in 1/256 trace point: (128 sub2 + 256 lane - back) / clocks a point,
// towards 0 as the firmware's own trig_of. A serial division, 14 clocks after go; the place before holds until then.
module trig_place (
    input                    clk,
    input                    rst,
    input                    go,        // a record is complete, the rest in step with it
    input             [25:0] sub2,      // half clocks into the word's window
    input                    lane,      // interleaved: half B's sample, half a clock on
    input              [7:0] back,
    input             [24:0] per,       // clocks a point, DIV or twice it
    output reg signed [10:0] place,
    output reg               ok         // place is the shown record's
);
    reg signed [33:0] num;
    reg        [33:0] mag;
    reg        [24:0] rem, d;           // less than the divisor: the quotient is below 1024 (2 points a word at most)
    reg         [9:0] q;
    reg         [3:0] n;
    reg               neg, s1, s2, s3;
    wire       [26:0] dif = {1'b0, rem, mag[9]} - {2'b00, d};      // without a borrow below d: bit 25 is 0
    wire              unused = &{1'b0, dif[25], mag[33]};
    initial {num, mag, rem, d, q, n, neg, s1, s2, s3} = {68'd0, 50'd0, 10'd0, 4'd0, 4'd0};
    initial {place, ok} = 12'd0;
    always @(posedge clk) begin
        {s1, s2} <= {go, s1};
        if (go) begin
            num <= $signed({1'b0, sub2, 7'd0}) + $signed({25'd0, lane, 8'd0}) - $signed({26'd0, back});
            d   <= per;
        end
        if (s1) begin
            neg <= num[33];
            mag <= num[33] ? -num : num;
        end
        if (s2) begin
            rem <= {2'b00, mag[32:10]};
            n   <= 4'd10;
        end else if (n != 4'd0) begin
            rem <= dif[26] ? {rem[23:0], mag[9]} : dif[24:0];
            q   <= {q[8:0], !dif[26]};
            mag <= {mag[32:0], 1'b0};
            n   <= n - 4'd1;
        end
        s3 <= n == 4'd1;
        if (s3) {place, ok} <= {neg ? -$signed({1'b0, q}) : $signed({1'b0, q}), 1'b1};
        if (go) {ok, n, s2, s3} <= 7'd0;
        if (rst) {ok, n, s1, s2, s3} <= 8'd0;
    end
endmodule
