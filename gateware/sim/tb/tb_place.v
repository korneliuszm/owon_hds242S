// trig_place alone against its formula at full width: every DIV, both lanes, the place 14 clocks after go, and a go
// that comes before the last one's end
`timescale 1ns/1ps
module tb_place;
    reg clk = 0, rst = 1, go = 0, lane = 0;
    always #4 clk = !clk;
    reg         [24:0] sub = 0, per = 1;
    reg         [7:0]  back = 0;
    wire signed [10:0] place;
    wire               ok;
    trig_place dut (.clk(clk), .rst(rst), .go(go), .sub2({sub, 1'b0}), .lane(lane), .back(back), .per(per), .place(place),
                    .ok(ok));
    integer i, n, bits, errors = 0, big = 0;
    reg signed [39:0] num, want;
    task start;
        begin
            bits = 1 + $unsigned($random) % 25;
            per  = $random & ((26'd1 << bits) - 1);
            if (per == 0) per = 1;
            if (i % 8 == 0) per = i % 16 == 0 ? 25'h1FFFFFE : 25'd256;
            // two points a word at most; interleaved lanes only where a word is a clock, as peak or as a sum
            sub  = per[24] || i % 3 != 0 ? $unsigned($random) % per : $unsigned($random) % (2 * per);
            if (i % 5 == 0) sub = per - 1;
            if (i % 7 == 0) sub = 0;
            lane = $random;
            back = $random;
            num  = $signed({15'd0, sub}) * 256 + (lane ? 256 : 0) - $signed({32'd0, back});
            want = num / $signed({15'd0, per});     // towards 0
            @(posedge clk) #1 go = 1;
            @(posedge clk) #1 go = 0;
        end
    endtask
    initial begin
        repeat (3) @(posedge clk);
        #1 rst = 0;
        for (i = 0; i < 20000; i = i + 1) begin
            if (i % 10 == 9) begin                  // dropped for the next
                start;
                repeat ($unsigned($random) % 12) @(posedge clk);
            end
            start;
            if (ok) errors = errors + 1;            // the place before is no longer the shown record's
            for (n = 1; !ok && n < 40; n = n + 1) @(posedge clk) #1;
            if (per > 510) big = big + 1;
            if (n != 14 || place !== want[10:0]) begin
                errors = errors + 1;
                if (errors < 10) $display("place %0d after %0d clocks, want %0d: sub %0d lane %0d back %0d per %0d",
                                          place, n, want, sub, lane, back, per);
            end
        end
        if (errors != 0 || big < 5000) $display("FAIL place: %0d wrong, %0d past the old width", errors, big);
        else $display("PASS place (%0d at more than 510 clocks a point)", big);
        $finish;
    end
endmodule
