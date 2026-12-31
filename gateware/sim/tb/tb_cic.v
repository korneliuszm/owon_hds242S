// High resolution's filter alone (cic.v): windows end to end at every length from the shortest, one channel and two, each
// word against sim/cic_model.py, which makes the runs. Between runs the samples and the history left behind are other.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_cic;
    localparam [2:0] ORDERS = `FH_HIRES_ORDERS;
    reg clk = 0, kill = 0, strobe = 0, take = 0, two = 0;
    always #4 clk = !clk;
    reg  signed [8:0] a = 0;
    reg  signed [7:0] b = 0;
    reg  [2:1]  order = 0;
    reg  [5:0]  shift = 0;
    wire        we, busy;
    wire [15:0] q;
    cic #(.ORDERS(ORDERS)) dut (.clk(clk), .kill(kill), .a(a), .b(b), .strobe(strobe), .take(take), .two(two), .order(order),
                                .shift(shift), .we(we), .q(q), .busy(busy));
    reg  [15:0] raw [0:4194400];
    reg  [15:0] s;
    integer     fi, fo, got, k, n, count, len, i, at, w, runs = 0, words = 0, wrong = 0, idle;
    reg [1023:0] name;
    reg         was = 0, given_up = 0;          // busy a clock ago; from a kill to the run
    always @(negedge clk) begin
        if (we && !given_up && at >= 0) begin
            $fwrite(fo, " %h", q);
            words = words + 1;
        end
        if (we && (given_up || !was)) wrong = wrong + 1;    // a word comes after a clock of busy, and none after a kill
        was = busy;
    end
    initial begin
        if (!$value$plusargs("cases=%s", name)) $finish;
        fi = $fopen(name, "r");
        if (!$value$plusargs("out=%s", name)) $finish;
        fo = $fopen(name, "w");
        while ($fscanf(fi, "%d %d %d %d %d %d", k, two, shift, n, count, len) == 6) begin
            for (i = 0; i < len; i = i + 1) got = $fscanf(fi, "%h", raw[i]);
            order = k == 1 ? 2'b00 : k == 2 ? 2'b01 : 2'b10;
            // noise ahead of the run, and two windows given up before their words are out
            at = -1;
            for (i = 0; i < 40; i = i + 1) begin
                @(posedge clk) #1 {a, b} = $random;
                {strobe, take} = i == 20 || i == 25 ? 2'b11 : 2'b00;
                kill = i == 26;
                if (i == 27) given_up = 1;
            end
            given_up = 0;
            at = 0;
            @(posedge clk) #1 strobe = 1;           // the last sample before the first window
            for (w = 0; w < count; w = w + 1)
                for (at = 0; at < n; at = at + 1) begin
                    @(posedge clk) #1 s = raw[w * n + at];
                    a = {s[7], s[7:0]};
                    b = s[15:8];
                    strobe = at == n - 1;
                    take = strobe && w >= k - 1;
                end
            @(posedge clk) #1 {strobe, take} = 2'b00;
            for (idle = 0; busy || we; idle = idle + 1) @(posedge clk) #1;
            if (idle > 20) $display("FAIL cic: busy %0d clocks after the last window", idle);
            $fwrite(fo, "\n");
            runs = runs + 1;
        end
        $fclose(fo);
        if (wrong != 0 || runs == 0) $display("FAIL cic: %0d words after a kill or without busy before", wrong);
        else $display("PASS cic (orders %b, %0d runs, %0d words)", ORDERS, runs, words);
        $finish;
    end
endmodule
