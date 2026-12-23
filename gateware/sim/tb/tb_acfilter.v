// trigger.v's AC coupling over long runs: from a clear through every step to 2^-20, 2^-24 and AC 31 (taken as 24),
// lanes and ilv both ways, against the plain formula acc += (in - acc) >>> step, compared every clock.
`timescale 1ns/1ps
module tb_acfilter;
    reg clk = 0;
    always #4 clk = !clk;
    reg               clear = 1, src = 0, ilv = 0;
    reg         [4:0] ac = 5'd20;
    reg signed  [7:0] s_a = 0, s_b = 0;
    wire              fire, fire_b, busy;
    wire        [7:0] back;
    trigger dut (.clk(clk), .clear(clear), .edge_sel(2'd0), .src(src), .ilv(ilv), .gen_src(1'b0), .gen_high(1'b0),
                 .kind(3'd0), .cond(2'd0), .ac(ac),
                 .level(8'sd0), .level2(8'sd0), .hyst(8'd0), .t1(32'd0), .t2(32'd0), .hold(32'd0), .count(16'd0),
                 .s_a(s_a), .s_b(s_b), .fire(fire), .fire_b(fire_b), .accept(1'b0), .back(back), .busy(busy));

    // The reference: the step found from the samples since the clear, the distance shifted in one go
    reg signed  [7:0] r_in, r_a1, r_b1, r_ya, r_yb;
    reg signed [33:0] r_acc, r_dist;
    reg         [4:0] r_step;
    reg        [31:0] r_age;
    function integer half(input integer x);                     // x / 2, rounded down
        half = x >= 0 ? x / 2 : -((1 - x) / 2);
    endfunction
    function signed [7:0] sat(input integer x);
        sat = x > 127 ? 8'sd127 : x < -128 ? -8'sd128 : x[7:0];
    endfunction
    // 1/2 at the first sample, halving each time the samples since the clear double, to 2^-AC, AC at most 24
    function [4:0] step_of(input [31:0] age, input [4:0] a);
        integer s;
        begin
            s = $clog2({1'b0, age} + 33'd1);                    // floor(log2(age)) + 1
            if (s > a) s = a;
            if (s > 24) s = 24;
            step_of = s[4:0];
        end
    endfunction
    wire signed [31:0] r_mean = r_acc >>> 24;
    always @(posedge clk) begin
        r_in <= ilv ? sat(half(s_a + s_b)) : src ? s_b : s_a;
        r_a1 <= src && !ilv ? s_b : s_a;
        r_b1 <= s_b;
        r_ya <= ac == 0 ? r_a1 : sat(r_a1 - r_mean);
        r_yb <= ac == 0 ? r_b1 : sat(r_b1 - r_mean);
        if (clear) begin
            r_acc  <= r_in * 34'sd16777216;
            r_dist <= 34'sd0;
            r_step <= 5'd0;
            r_age  <= 32'd1;
        end else begin
            r_acc  <= r_acc + (r_dist >>> r_step);
            r_dist <= r_in * 34'sd16777216 - r_acc;
            r_step <= step_of(r_age, ac);
            r_age  <= r_age + 32'd1;
        end
    end

    // Stimulus and comparison at each falling edge. The signal: a slow ramp while the step shrinks, then a step up to
    // 110 and one down to -110 (each a quarter of the mean's time or more), noise of +-16 on top
    integer seed = 5, errors = 0, wrong = 0, t = 0, t1 = 0, t2 = 0, n = 0, rs = 0, m1 = 0, m2 = 0, m3 = 0;
    integer clip_hi = 0, clip_lo = 0, base, noise, k;
    integer moves [0:24];
    reg [24:0] seen = 0;
    reg armed = 0, running = 0;
    always @(negedge clk) begin
        if (armed && (dut.acc !== r_acc || dut.ya !== r_ya || dut.yb !== r_yb)) begin
            wrong = wrong + 1;
            if (wrong <= 6)
                $display("FAIL acfilter: ac %0d ilv %0d src %0d, clock %0d after the clear: acc %h ya %0d yb %0d,",
                         ac, ilv, src, t, dut.acc, dut.ya, dut.yb, " expected %h %0d %0d (step 2^-%0d)",
                         r_acc, r_ya, r_yb, r_step);
        end
        if (running) begin
            seen[r_step] = 1'b1;
            if ((r_dist >>> r_step) != 34'sd0) moves[r_step] = moves[r_step] + 1;
            clip_hi = clip_hi + (r_ya == 8'sd127 || r_yb == 8'sd127);
            clip_lo = clip_lo + (r_ya == -8'sd128 || r_yb == -8'sd128);
            if (t == t1) m1 = r_mean;
            if (t == t2) m2 = r_mean;
            t = t + 1;
            if (t == n) begin
                m3 = r_mean;
                running = 0;
            end
        end
        base = t < t1 ? -20 + (t >>> rs) : t < t2 ? 110 : -110;
        noise = $unsigned($random(seed)) % 33;
        s_a = sat(base + noise - 16);
        noise = $unsigned($random(seed)) % 33;
        s_b = sat(base + noise - 16);
    end

    task run(input [4:0] a, input i, input s, input long);
        integer top, p;
        begin
            @(negedge clk) #1;
            ac = a;
            ilv = i;
            src = s;
            clear = 1;
            top = a > 24 ? 24 : a;
            // the last step is reached at 2^(top-1) samples; long: past 2^25 - 1, where the design's sample count stops
            p = 1 << (top - (long ? 1 : 2));
            t1 = long ? 1 << top : (1 << (top - 1)) + (1 << (top - 3));
            t2 = t1 + p;
            n = t2 + p + 4096;
            rs = top - 5;
            seen = 0;
            for (k = 0; k <= 24; k = k + 1) moves[k] = 0;
            repeat (3) @(negedge clk);
            #1 armed = 1;
            clear = 0;
            t = 0;
            running = 1;
            wait (!running);
            for (k = 1; k <= top; k = k + 1)
                if (!seen[k] || (k >= 4 && moves[k] == 0)) begin
                    $display("FAIL acfilter: ac %0d ilv %0d src %0d: step 2^-%0d %0s", a, i, s, k,
                             seen[k] ? "never moved the mean" : "never taken");
                    errors = errors + 1;
                end
            // the mean must have moved at least an eighth of the way to each new level, and not past it
            if (m2 - m1 < (110 - m1) / 8 || m2 > 114 || m2 - m3 < (m2 + 110) / 8 || m3 < -114) begin
                $display("FAIL acfilter: ac %0d ilv %0d src %0d: the mean went %0d, %0d, %0d", a, i, s, m1, m2, m3);
                errors = errors + 1;
            end
            $display("acfilter: ac %0d ilv %0d src %0d: %0d clocks, steps to 2^-%0d, mean %0d -> %0d -> %0d",
                     a, i, s, n, top, m1, m2, m3);
        end
    endtask

    initial begin
        run(5'd20, 1'b0, 1'b0, 1'b0);
        run(5'd20, 1'b0, 1'b1, 1'b0);
        run(5'd20, 1'b1, 1'b0, 1'b0);
        run(5'd20, 1'b1, 1'b1, 1'b0);
        if (!$test$plusargs("short")) begin        // run.py gives +short to Icarus and with --quick
            run(5'd24, 1'b0, 1'b1, 1'b0);
            run(5'd31, 1'b1, 1'b0, 1'b1);
        end
        if (clip_hi == 0 || clip_lo == 0) begin
            $display("FAIL acfilter: no output clipped (%0d high, %0d low)", clip_hi, clip_lo);
            errors = errors + 1;
        end
        if (errors == 0 && wrong == 0) $display("PASS acfilter (%0d clipped high, %0d low)", clip_hi, clip_lo);
        $finish;
    end
endmodule
