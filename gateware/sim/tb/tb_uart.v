// Serial triggers, the UART receiver alone (tb_uartcap.v: in the design): random formats, speeds and conditions, frames with wrong parity and
// stop bits, spikes, silences and a sender up to 2.5 % off, each hit against what the sender knows it sent and when.
`timescale 1ns/1ps
module tb_uart;
    integer errors = 0, setup_no = 0;
    task fail(input [8*60-1:0] what);
        begin
            errors = errors + 1;
            if (errors < 30) $display("FAIL uart: %0s (setup %0d, %0.1f us)", what, setup_no, $realtime / 1000);
        end
    endtask

    // ---- the receiver alone
    reg clk = 0;
    always #4 clk = !clk;
    integer n = 0;
    reg        rst = 1, inv = 0, wire_ = 1;         // wire_: the line, 1 idle
    reg [7:0]  s = 0, level = 0, hyst = 12;
    reg [15:0] setup = 0, nth = 0;
    reg [1:0]  cond = 0;
    reg [31:0] bit_time = 32'h1000, idle = 0;
    wire       hit;
    trig_uart dut (.clk(clk), .rst(rst), .s(s), .inv(inv), .level(level), .hyst(hyst), .setup(setup), .cond(cond),
                   .bit_time(bit_time), .idle(idle), .nth(nth), .hit(hit));
    integer wanted = 0, lat_min = 1000, lat_max = -1000, noise, late;
    // The hits to come, by the middle of the bit that decides, in clocks: a hit is up to 12 clocks later, which at
    // 8 clocks a bit is within the next frame
    integer due [0:255];
    reg [7:0] put = 0, take = 0;
    reg       sure = 0;                             // the receiver must be in step
    always @(posedge clk) begin
        n <= n + 1;
        noise = $random % 6;
        s <= $signed(level) + (wire_ ^ inv ? 40 : -40) + noise;
        if (hit && sure) begin
            late = n - due[take];
            if (put == take || late < 0) fail("a hit for nothing sent");
            else begin
                take = take + 1;
                if (late < lat_min) lat_min = late;
                if (late > lat_max) lat_max = late;
            end
        end
        if (put != take && n - due[take] > 12) begin
            fail("no hit");
            take = take + 1;
        end
    end

    real    t;                                      // the sender's time, in clocks
    real    spb, rpb;                               // a bit's clocks: as sent, as the receiver has it
    task until_t(input real when_);                 // the line changes on the clock at or after when_
        while (n < when_) @(posedge clk);
    endtask

    integer nbits, par, odd, what, stop;
    reg     burst_known;
    integer in_burst;
    real    quiet_from;
    function counts(input [7:0] v, input badpar, input badstop);
        case (what)
            1: counts = 1;
            2: counts = !badstop;
            3: counts = !badstop && (cond == 0 ? v == setup[7:0] : cond == 1 ? v != setup[7:0] :
                                      cond == 2 ? v > setup[7:0] : v < setup[7:0]);
            4: counts = badpar;
            default: counts = badstop;
        endcase
    endfunction
    task frame(input [7:0] v, input badpar, input badstop);
        integer i, want;
        reg     p;
        real    t0;
        begin
            if (t - quiet_from > idle - 12 && t - quiet_from < idle + 12) t = t + 24;   // neither yes nor no
            if (nth != 0 && t - quiet_from > idle) begin
                burst_known = 1;
                in_burst = 0;
            end
            in_burst = in_burst + 1;
            want = counts(v, badpar, badstop) && (nth == 0 || (burst_known && in_burst == nth));
            p = odd ^ badpar;
            until_t(t);
            t0 = n;
            if (sure && want) begin
                due[put] = $rtoi(t0 + (what == 1 ? 0.5 : nbits + par + 1.5) * rpb);
                put = put + 1;
                wanted = wanted + 1;
            end
            wire_ <= 0;
            for (i = 0; i < nbits; i = i + 1) begin
                t = t + spb;
                until_t(t);
                wire_ <= v[i];
                p = p ^ v[i];
            end
            if (par) begin
                t = t + spb;
                until_t(t);
                wire_ <= p;
            end
            t = t + spb;
            until_t(t);
            wire_ <= !badstop;
            t = t + spb;
            until_t(t);
            wire_ <= 1;
            t = t + (stop - 1) * spb;
            quiet_from = badstop ? t - (stop - 1) * spb : t0 + (nbits + par + 1.5) * rpb;
        end
    endtask
    task silence(input real clocks, input spikes);
        real end_;
        begin
            end_ = t + clocks;
            if (spikes && clocks > 40 + 2 * spb) begin      // far below half a bit
                until_t(t + 20);
                wire_ <= 0;
                repeat (1 + $unsigned($random) % (spb > 30 ? 6 : 2)) @(posedge clk);
                wire_ <= 1;
            end
            t = end_;
            until_t(t - 1);
        end
    endtask
    integer i, j, m, setups;
    reg [7:0] v, mask;
    reg       bp, bs;
    task alone;
        for (setup_no = 1; setup_no <= setups; setup_no = setup_no + 1) begin
            repeat (20) @(posedge clk);             // the last hit is out
            m = $unsigned($random) % 4;
            rpb = m == 0 ? 8 + ($unsigned($random) % 2000) / 256.0 : m == 1 ? 12.5 : m == 2 ? 20 + $unsigned($random) % 60
                  : 100 + $unsigned($random) % 400 + ($unsigned($random) % 256) / 256.0;
            bit_time = $rtoi(rpb * 256);
            spb = rpb * (1 + ($random % 250) / 10000.0);
            nbits = 5 + $unsigned($random) % 4;
            par = $random;
            par = par & 1;
            odd = $random;
            odd = odd & par;
            what = 1 + $unsigned($random) % 5;
            stop = 1 + $unsigned($random) % 2;
            cond = $random;
            mask = 8'hFF >> (8 - nbits);
            v = $random;
            v = v & mask;
            setup = {1'b0, odd[0], par[0], 2'd0, what[2:0], v};
            setup[12:11] = nbits - 5;
            inv = $random;
            level = $random % 40;
            hyst = $unsigned($random) % 31;
            nth = $unsigned($random) % 3 == 0 ? 1 + $unsigned($random) % 5 : 0;
            idle = $rtoi(rpb * (3 + $unsigned($random) % 20));
            wire_ <= 1;
            {burst_known, sure} = 2'b00;
            in_burst = 0;
            rst = 1;
            repeat (10) @(posedge clk);
            rst = 0;
            t = n + 3;
            quiet_from = t + 1e9;
            if (setup_no % 4 == 0) begin                // into the middle of traffic without a gap; bytes at random
                for (i = 0; i < 60; i = i + 1) frame($random & mask, 0, 0);
            end else begin
                quiet_from = t;
                silence(14 * rpb + 20, 0);
            end
            sure = setup_no % 4 != 0;
            // out of step it may take long; this many frames later with a gap it must not
            if (!sure) begin
                silence(rpb * 40, 0);
                {burst_known, sure} = 2'b01;
                in_burst = 0;
                quiet_from = t - 30 * rpb;
            end
            for (i = 0; i < 40; i = i + 1) begin
                v = $unsigned($random) % 3 == 0 ? setup[7:0] : $unsigned($random) % 3 == 0 ? setup[7:0] + 1 : $random;
                bp = par && $unsigned($random) % 6 == 0;
                bs = $unsigned($random) % 8 == 0;
                if (bs && $random & 1) v = 0;
                frame(v & mask, bp, bs);
                j = $unsigned($random) % 6;
                if (bs || j == 0) silence(6 + $unsigned($random) % $rtoi(rpb), 0);
                if (j == 1 && nth != 0) silence(idle + 20 + 2 * rpb, $random);
                if (j == 2) silence(rpb * 0.4 * ($unsigned($random) % 4), 0);
            end
        end
    endtask

    initial begin
        #900000000 $display("FAIL uart: still running");
        $finish;
    end
    // Begun anywhere in traffic without a gap: nothing counts until it is in step, so every hit is a stop bit's
    // middle. The text's bytes read wrong from every other place sooner or later
    integer phase, own, seen, first_hit;
    reg [63:0] words = "FreeHDS ";
    // The shortest bit, 8 clocks, 8E1 without a gap from a sender 3 % fast: a start may follow the stop bit's sample at once
    task quick;
        begin
            sure = 0;
            {setup, inv, level, hyst, cond, nth} = {16'h3A00, 1'b0, 8'd0, 8'd12, 2'd0, 16'd0};
            bit_time = 8 * 256;
            rst <= 1;
            wire_ <= 1;
            seen = 0;
            repeat (20) @(posedge clk);
            rst <= 0;
            repeat (200) @(posedge clk);
            for (i = 0; i < 400 * 8536 / 100; i = i + 1) begin          // 11 bits of 7.76 clocks a frame
                own = i * 100 / 776;
                phase = own / 11;
                j = own % 11;
                late = (phase * 37 + 11) & 255;                         // the byte
                wire_ <= j == 10 || (j == 9 ? ^late[7:0] : j != 0 && late[j - 1]);
                @(posedge clk);
                if (hit) seen = seen + 1;
            end
            wire_ <= 1;
            repeat (200) begin
                @(posedge clk);
                if (hit) seen = seen + 1;
            end
            if (seen != 400) begin
                $display("  %0d of 400", seen);
                fail("frames lost from a fast sender at 8 clocks a bit");
            end
        end
    endtask
    task midway;
        begin
        sure = 0;
        for (phase = 0; phase < 1600; phase = phase + 37) begin
            {setup, inv, level, hyst, cond, nth} = {16'h1A00, 1'b0, 8'd0, 8'd12, 2'd0, 16'd0};
            bit_time = 20 * 256;
            rst <= 1;
            {seen, first_hit} = 64'd0;
            for (i = 0; i < 48000; i = i + 1) begin
                @(posedge clk);
                own = i % 1600;
                rst <= i < 1600 + phase;
                j = (own % 200) / 20;
                wire_ <= j == 9 || (j != 0 && words[63 - 8 * (own / 200) - 8 + j]);
                if (hit) begin
                    if (seen == 0) first_hit = i - 1600 - phase;
                    seen = seen + 1;
                    late = (own + 10) % 200;                    // since the middle of the last stop bit
                    if (late < 7 || late > 10) fail("a hit while out of step");
                end
            end
            if (seen < 50) fail("never in step");
            if (first_hit < 15 * 200) fail("in step after fewer than 16 frames");
        end
        end
    endtask
    initial begin
        setups = 1200;
        alone;
        midway;
        quick;
        repeat (20) @(posedge clk);
        $display("uart: %0d hits in %0d setups, %0d to %0d clocks after the bit's middle", wanted, setups, lat_min, lat_max);
        if (wanted < 5000) fail("too few hits to tell");
        if (lat_max - lat_min > 1) fail("the hit's delay moves");
        if (errors == 0) $display("PASS uart");
        else $display("FAIL uart: %0d errors", errors);
        $finish;
    end
endmodule
