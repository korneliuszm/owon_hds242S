// Serial triggers, I2C's receiver alone (tb_i2ccap.v: in the design; docs/gateware-i2c.md): a bus with slow edges, noise, spikes, stretched
// clocks, repeated and misplaced STARTs, bytes cut short, wrong addresses and missing acknowledges, from 10 kHz to 3.4 MHz.
// Every hit is checked to the clock against what the sender meant and when the deciding edge crossed its threshold.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_i2c;
    localparam PAIR = `FH_I2C == 1 ? 1 : 2;
    localparam DELAY = 19;                          // clocks from the first sample past the threshold to the hit
    integer errors = 0, setup_no = 0;
    reg clk = 0;
    always #4 clk = !clk;
    integer n = 0;
    reg         rst = 1, inv = 0;
    reg  [7:0]  s = 0, s2 = 0, level = 0, level2 = 0, hyst = 12;
    reg  [15:0] setup = 16'h9900, nth = 0;
    reg  [1:0]  cond = 0;
    reg  [31:0] bytes = 0, prior = 0;

    wire        hit;
    trig_uart #(.I2C(PAIR)) dut (.clk(clk), .rst(rst), .s(s), .inv(inv), .level(level), .hyst(hyst), .setup(setup),
        .cond(cond), .bit_time(bytes), .idle(prior), .nth(nth), .s2(s2), .level2(level2), .hit(hit));

    // ---- the lines: 0 SDA, 1 SCL. val runs to its target by its slope; a spike is a few samples on the other side
    reg     to [0:1];                               // the target, 1 high
    integer val [0:1], amp [0:1], up_by, down_by, noise, spike [0:1], spikes, calm [0:1];
    integer high, low, hold, stretch, late;
    reg     early, counts;                          // counts: the next SCL rise is the one that decides
    task fail(input [8*60-1:0] what_);
        begin
            errors = errors + 1;
            if (errors < 30) $display("FAIL i2c: %0s (setup %0d, clock %0d; type %0d, setup %h, T2 %h, T1 %h, cond %0d, N %0d)", what_,
                                      setup_no, n, setup[10:8], setup, bytes, prior, cond, nth);
            if (errors < 30) $display("  SCL high %0d, low %0d, hold %0d, late %0d, early %0d, stretch %0d; slopes %0d, %0d, heights %0d, %0d, HYST %0d, noise %0d, spikes %0d",
                                      high, low, hold, late, early, stretch, up_by, down_by, amp[0], amp[1], hyst, noise, spikes);
        end
    endtask
    // The monitor: hysteresis, then a change that has lasted 6 samples is the line's, dated by its first
    integer raw [0:1], stable [0:1], since [0:1], edge_at [0:1];
    integer l, x, lev, h;
    integer due [0:255];
    reg [7:0] put = 0, take = 0;
    integer wanted = 0, spiked = 0;
    initial for (l = 0; l < 2; l = l + 1) begin
        to[l] = 1;
        {val[l], amp[l], spike[l], calm[l], raw[l], stable[l], since[l], edge_at[l]} = {32'd40, 32'd40, 32'd0, 32'd0, 32'd1, 32'd1, 32'd0, 32'd0};
    end
    always @(posedge clk) begin
        n = n + 1;
        h = hyst == 0 ? 1 : hyst;
        for (l = 0; l < 2; l = l + 1) begin
            if (to[l] && val[l] < amp[l]) val[l] = val[l] + up_by > amp[l] ? amp[l] : val[l] + up_by;
            if (!to[l] && val[l] > -amp[l]) val[l] = val[l] - down_by < -amp[l] ? -amp[l] : val[l] - down_by;
            x = val[l];
            calm[l] = (val[l] == amp[l] || val[l] == -amp[l]) ? calm[l] + 1 : 0;
            if (calm[l] == 0) spike[l] = 0;         // a spike in a slow edge can be the edge: none there
            if (spike[l] != 0) begin
                x = -x;
                spike[l] = spike[l] > 0 ? spike[l] - 1 : 0;
                calm[l] = 0;
            end else if (spikes != 0 && calm[l] > 8 && $unsigned($random) % spikes == 0) begin
                spike[l] = 1 + $unsigned($random) % 4;      // and this sample
                x = -x;
                calm[l] = 0;
                spiked = spiked + 1;
            end
            x = x + (noise == 0 ? 0 : $random % (noise + 1));
            if (x >= h) begin
                if (raw[l] == 0) since[l] = n;
                raw[l] = 1;
            end else if (x <= -h) begin
                if (raw[l] == 1) since[l] = n;
                raw[l] = 0;
            end
            if (raw[l] != stable[l] && n - since[l] == 5) begin
                stable[l] = raw[l];
                edge_at[l] = since[l];
            end
            lev = (l == 0 ? $signed(level) : $signed(level2)) + (inv ? -x : x);
            lev = lev > 127 ? 127 : lev < -128 ? -128 : lev;
            if (l == 0) s <= lev;
            else s2 <= lev;
        end
        if (hit) begin
            if (put == take) fail("a hit for nothing sent");
            else begin
                if (n - due[take] != DELAY) begin
                    if (errors < 5) $display("  %0d clocks after", n - due[take]);
                    fail("a hit at another clock");
                end
                take = take + 1;
            end
        end else if (put != take && n - due[take] > DELAY) begin
            fail("no hit");
            take = take + 1;
        end
    end

    // ---- what counts, from what was sent
    integer type_, k_data;
    reg     known;                                  // since the reset: a START was seen
    reg [7:0] a_byte, last_byte;
    reg     last_is_data;
    task expect_(input integer line_);
        begin
            due[put] = edge_at[line_];
            put = put + 1;
            wanted = wanted + 1;
        end
    endtask
    function of_byte(input [7:0] v, input is_addr, input nacked);
        reg cmp, a_ok, before_ok;
        reg [7:0] m;
        begin
            m = v & bytes[23:16];
            cmp = cond == 0 ? m == setup[7:0] : cond == 1 ? m != setup[7:0] : cond == 2 ? m > setup[7:0] : m < setup[7:0];
            a_ok = known && ((a_byte ^ bytes[7:0]) & bytes[15:8]) == 0;
            before_ok = PAIR == 1 || prior[15:8] == 0 || (last_is_data && ((last_byte ^ prior[7:0]) & prior[15:8]) == 0);
            of_byte = a_ok && !(setup[13] && nacked) && !(setup[14] && !nacked) &&
                      (type_ == 4 ? is_addr : type_ == 5 ? !is_addr && cmp && before_ok && (nth == 0 || nth == k_data) : type_ == 6);
        end
    endfunction

    // ---- the sender
    task settle(input integer line_, input v);      // the line's target, and until the monitor has it there
        integer give_up;
        begin
            to[line_] = v;
            give_up = n + 100000;
            while (stable[line_] != v && n < give_up) @(posedge clk);
            if (n >= give_up) fail("the bench's own line is stuck");
        end
    endtask
    task until_n(input integer when_);
        while (n < when_) @(posedge clk);
    endtask
    task clock_up;
        begin
            settle(1, 1);
            if (counts) expect_(1);
            counts = 0;
            until_n(edge_at[1] + high);
        end
    endtask
    task clock_down;                                // and the low time's first part
        begin
            settle(1, 0);
            until_n(edge_at[1] + hold);
        end
    endtask
    // A bit, from SCL low to SCL low. early: SDA leaves its old level a little before SCL has fallen, which is no START
    task bit_(input v);
        begin
            to[0] = v;
            repeat (late) @(posedge clk);
            settle(0, v);
            until_n(edge_at[1] + low + ($unsigned($random) % 8 == 0 ? $unsigned($random) % (stretch + 1) : 0));
            clock_up;
        end
    endtask
    task start_;                                    // from any state of SCL
        begin
            if (stable[1] == 0) begin
                settle(0, 1);
                until_n(edge_at[1] + low);
                clock_up;
            end
            until_n(edge_at[1] + high + hold);
            settle(0, 0);
            if (type_ == 1 || (type_ == 3 && known)) expect_(0);
            known = 1;
            k_data = 0;
            last_is_data = 0;
            until_n(edge_at[0] + (high > 20 ? high : 20));
            clock_down;
        end
    endtask
    task stop_;
        begin
            settle(0, 0);
            until_n(edge_at[1] + low);
            clock_up;
            until_n(edge_at[1] + (high > 20 ? high : 20));
            settle(0, 1);
            if (type_ == 2) expect_(0);
            known = 0;
            until_n(edge_at[0] + (low > 20 ? low : 20));
        end
    endtask
    task send(input [7:0] v, input is_addr, input nacked);
        integer i;
        begin
            for (i = 7; i >= 0; i = i - 1) begin
                bit_(v[i]);
                if (early && i != 0 && v[i] != v[i - 1]) begin      // SCL falls 1 to 3 samples after SDA has left
                    to[0] = v[i - 1];
                    repeat (1 + $unsigned($random) % 3) @(posedge clk);
                end
                clock_down;
            end
            if (is_addr) a_byte = v;
            else k_data = k_data + 1;
            counts = known && of_byte(v, is_addr, nacked);
            bit_(nacked);
            last_byte = v;
            last_is_data = !is_addr;
            clock_down;
        end
    endtask

    integer i, j, m, frames, setups, bits;
    reg [7:0] v;
    task transaction;
        integer count, b;
        begin
            start_;
            for (b = $unsigned($random) % 3; b >= 0; b = b - 1) begin   // repeated STARTs between
                v = $unsigned($random) % 2 ? bytes[7:0] ^ ($unsigned($random) % 3 == 0 ? 8'h01 : 8'h00) : $random;
                send(v, 1, $unsigned($random) % 4 == 0);
                count = $unsigned($random) % 5;
                for (j = 0; j < count; j = j + 1) begin
                    v = $unsigned($random) % 2 ? setup[7:0] : $unsigned($random) % 2 ? prior[7:0] : $random;
                    if ($unsigned($random) % 6 == 0) v = v + 1;
                    send(v, 0, $unsigned($random) % 4 == 0);
                end
                if ($unsigned($random) % 5 == 0) begin                  // a byte cut short
                    bits = 1 + $unsigned($random) % 7;                  // (after 8 the STOP's own clock would end it)
                    for (i = 0; i < bits; i = i + 1) begin
                        bit_($random);
                        clock_down;
                    end
                end
                if (b != 0) start_;
            end
            stop_;
            if ($unsigned($random) % 6 == 0) begin                      // clocks and no START: not a byte
                bits = 1 + $unsigned($random) % 12;
                clock_down;
                for (i = 0; i < bits; i = i + 1) begin
                    bit_(1);
                    if (i != bits - 1) clock_down;
                end
            end
        end
    endtask

    task choose;
        begin
            type_ = 1 + $unsigned($random) % 9;
            type_ = type_ > 6 ? 5 : type_;
            v = $random;
            bytes = {8'd0, 8'hFF, 8'hFF, v};
            case ($unsigned($random) % 5)
                0: bytes[15:8] = 8'hFE;                                 // read or write
                1: bytes[15:8] = 8'h01;                                 // only which
                2: bytes[15:8] = 8'h00;
                3: bytes[15:8] = $random;
                default: ;
            endcase
            if ($unsigned($random) % 3 == 0) bytes[23:16] = $random;
            v = $random;
            prior = {16'd0, $unsigned($random) % 2 ? 8'h00 : $unsigned($random) % 2 ? 8'hFF : 8'hF0, v};
            v = $random;
            setup = {1'b1, 2'd0, 2'd3, 3'd0, v & bytes[23:16]};
            setup[10:8] = type_;
            j = $unsigned($random) % 4;
            setup[14:13] = j > 2 ? 0 : j;
            cond = $unsigned($random) % 2 ? 0 : $random;
            nth = type_ == 5 && $unsigned($random) % 3 == 0 ? 1 + $unsigned($random) % 4 : 0;
            inv = $unsigned($random) % 6 == 0;
            level = $random % 60;
            level2 = $random % 60;
            hyst = $unsigned($random) % 26;
        end
    endtask
    task speed;
        begin
            m = $unsigned($random) % 40;
            stretch = 60;
            if (m < 6) begin                        // 3.4 MHz: SCL 64 ns high
                {high, low, hold} = {32'd8, 32'd20, 32'd1};
                up_by = 25;
                down_by = 30;
                stretch = 20;
            end else if (m < 18) begin              // 1 MHz: 260 and 500 ns
                {high, low, hold} = {32'd33, 32'd63, 32'd1};
                up_by = 5 + $unsigned($random) % 30;
                down_by = 10 + $unsigned($random) % 40;
            end else if (m < 30) begin              // 400 kHz, rises of up to 300 ns and more
                {high, low, hold} = {32'd75, 32'd163, 32'd5};
                up_by = 2 + $unsigned($random) % 12;
                down_by = 5 + $unsigned($random) % 40;
                stretch = 1000;
            end else if (m < 39) begin              // 100 kHz, 1 us and more
                {high, low, hold} = {32'd500, 32'd588, 32'd38};
                up_by = 1 + $unsigned($random) % 3;
                down_by = 1 + $unsigned($random) % 20;
                stretch = 3000;
            end else begin                          // 10 kHz
                {high, low, hold} = {32'd6250, 32'd6250, 32'd38};
                up_by = 1;
                down_by = 1;
            end
            late = $unsigned($random) % 3 == 0 && low > 60 ? $unsigned($random) % (low / 4) : 0;
            // early: with both this fast, SDA and SCL cross within a clock or two of each other's start
            for (l = 0; l < 2; l = l + 1) amp[l] = 34 + $unsigned($random) % 30;
            if (m < 6) {amp[0], amp[1]} = {2{32'd40}};
            noise = $unsigned($random) % 3 == 0 ? 0 : $unsigned($random) % (hyst == 0 ? 1 : hyst);    // else one edge is several
            if (noise > 8 && m < 6) noise = 8;
            for (l = 0; l < 2; l = l + 1)           // a settled line stays past its threshold, or a spike would outlast itself
                if (noise > amp[l] - hyst - 1) noise = amp[l] - hyst - 1;
            spikes = m < 6 || $unsigned($random) % 2 ? 0 : 30 + $unsigned($random) % 200;
            early = up_by >= 25 && down_by >= 25 && spikes == 0;
        end
    endtask

    // A reset of one clock, as a new setup gives, with a line on its way up and a spike soon after: no STOP by either
    task fresh;
        begin
            {noise, spikes, up_by, down_by, amp[0], amp[1]} = {32'd0, 32'd0, 32'd200, 32'd200, 32'd40, 32'd40};
            {inv, level, level2, hyst, cond, nth} = 0;
            setup = 16'h9A00;
            for (i = 0; i < 16; i = i + 1) begin
                to[1] = 1;
                to[0] = 0;
                repeat (40) @(negedge clk);
                rst = 1;
                to[0] = 1;
                @(negedge clk) rst = 0;
                repeat (i) @(negedge clk);
                to[0] = 0;
                repeat (3) @(negedge clk);
                to[0] = 1;
                repeat (60) @(negedge clk);
            end
        end
    endtask

    initial begin
        up_by = 10;
        down_by = 10;
        {noise, spikes, high, low, hold, late, early} = {32'd0, 32'd0, 32'd75, 32'd163, 32'd5, 32'd0, 1'b0};
        stretch = 0;
        counts = 0;
        known = 0;
        setups = $test$plusargs("short") ? 100 : 1500;
        for (setup_no = 1; setup_no <= setups; setup_no = setup_no + 1) begin
            repeat (DELAY + 12) @(posedge clk);
            if (put != take) fail("no hit before the next setup");
            rst = 1;
            known = 0;
            choose;
            speed;
            // Begun in the middle of traffic one time in four: any state of the lines, and nothing counts before a START or a STOP
            j = $unsigned($random) % 4 == 0 ? $unsigned($random) % 4 : 3;
            settle(1, 0);
            settle(0, j[0]);
            settle(1, j[1]);
            repeat (200) @(posedge clk);
            rst = 0;
            repeat (80) @(posedge clk);
            if (j != 3) begin
                if (stable[1] == 1) clock_down;
                bits = $unsigned($random) % 20;
                for (i = 0; i < bits; i = i + 1) begin
                    bit_($random);
                    clock_down;
                end
                if ($unsigned($random) % 2) start_;
                stop_;
            end
            frames = m == 39 ? 1 : 3;
            repeat (frames) transaction;
        end
        repeat (DELAY + 12) @(posedge clk);
        fresh;
        $display("i2c: %0d hits in %0d setups, all %0d clocks after their edge; %0d spikes", wanted, setups, DELAY, spiked);
        if (wanted < 2 * setups) fail("too few hits to tell");
        if (errors == 0) $display("PASS i2c");
        else $display("FAIL i2c: %0d errors", errors);
        $finish;
    end
    initial begin
        #4000000000 $display("FAIL i2c: still running");
        $finish;
    end
endmodule
