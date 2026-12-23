// Averaging as a run (ACQ_MODE bit 9): acquire with its walk, record_port and the memory. A noisy periodic signal in each
// format, with delays, dividers, readers on the port, Auto's captures, Single's N and stops at any moment; every average
// is checked against the samples as they came, so each capture's words, its trigger and the walk's start are too.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_avgrun;
    localparam AW = 10, SIZE = 1 << AW, HALF = SIZE / 2, H = 65536;
    reg clk = 0, rst = 1;
    always #4 clk = !clk;
    reg               wr = 0, p_busy = 0, b_req = 0, noisy = 0, dead = 0;
    reg      [7:0]    wa = 0, ra = `R_ACQ_STATUS;
    reg      [15:0]   wd = 0;
    reg signed [7:0]  s_a = 0, s_b = 0;
    wire              we, r_ok, r_one, r_hires, r_new, r_placed, v_req, v_gnt, v_val, w_begin;
    wire signed [10:0] r_place;
    wire     [AW:0]   r_len;
    wire     [AW-1:0] waddr, first, raddr, r_mask, r_base, w_mask, w_base, v_addr;
    wire     [15:0]   wdata, rdata, rd;
    reg      [AW-1:0] b_addr = 0;
    acquire #(.AW(AW)) acq (.clk(clk), .gen_cycle(1'b0),
                            .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(1'b0), .rd_busy(1'b0),
                            .p_busy(p_busy), .p_mask({1'b0, {(AW - 1){1'b1}}}), .p_base({AW{1'b0}}), .rd(rd), .s_a(s_a),
                            .s_b(s_b), .we(we), .waddr(waddr), .wdata(wdata), .first(first), .rec_ok(r_ok),
                            .rec_mask(r_mask), .rec_base(r_base), .rec_one(r_one), .rec_hires(r_hires), .rec_len(r_len),
                            .rec_new(r_new), .w_begin(w_begin), .w_mask(w_mask), .w_base(w_base), .rec_place(r_place),
                            .rec_placed(r_placed), .v_req(v_req), .v_addr(v_addr), .v_gnt(v_gnt), .v_val(v_val),
                            .rdata(rdata));
    record_mem #(.AW(AW)) mem (.clk(clk), .we(we), .waddr(waddr), .wdata(wdata), .raddr(raddr), .rdata(rdata));
    record_port #(.AW(AW)) port_r (.clk(clk), .a_req(1'b0), .a_addr({AW{1'b0}}), .a_mask({AW{1'b1}}),
                                   .a_base({AW{1'b0}}), .b_mask({AW{1'b1}}), .b_base({AW{1'b0}}), .b_req(b_req),
                                   .b_addr(b_addr), .c_req(v_req), .c_addr(v_addr), .c_gnt(v_gnt), .c_val(v_val),
                                   .raddr(raddr));
    wire integer      m_wrong, m_hits;        // words read unlike the memory's; reads at a word being written
    record_watch #(.AW(AW)) watch (.clk(clk), .asked(b_req || v_gnt), .we(we), .waddr(waddr), .wdata(wdata), .raddr(raddr),
                                   .rdata(rdata), .wrong(m_wrong), .hits(m_hits));
    integer errors = 0, seed = 3, r, i, k, t = 0, period = 100, amp = 2;
    task bad(input [8*60:1] what);
        begin
            errors = errors + 1;
            if (errors < 12) $display("FAIL avgrun: %0s, run %0d (%0t)", what, r, $time);
        end
    endtask
    // ---- the signal, two steps of one shape a clock for the interleaved lanes; its history as acquire takes it
    function integer shape(input integer x);                // 0 to 2 x period: a triangle with a notch
        begin
            shape = x < period ? x * 160 / period - 80 : 240 - x * 160 / period;
            if (x > period * 5 / 4 && x < period * 5 / 4 + 6) shape = 20;
        end
    endfunction
    reg signed [7:0] h_a [0:H-1], h_b [0:H-1];
    integer c = 0, cap_at = 0, ilv = 0;
    always @(posedge clk) begin
        h_a[c % H] = acq.a;
        h_b[c % H] = acq.b;
        if (acq.accept) cap_at = c - acq.sub;               // the trigger's window began here
        c = c + 1;
        #1;
        t = (t + 2) % (2 * period);
        s_a = dead ? 0 : shape(t) + $random(seed) % amp;
        s_b = dead ? 0 : ilv ? shape((t + 1) % (2 * period)) + $random(seed) % amp : -shape((t + 37) % (2 * period));
        b_addr = waddr + $urandom % 4;                      // about where a capture or the walk writes
        b_req = noisy && $unsigned($random(seed)) % 3 != 0;
    end
    reg [15:0] copy [0:SIZE-1];
    always @(posedge clk) if (we) copy[waddr] <= wdata;

    // ---- the model
    integer two, div, pre, post, delay, l2, single, pts, count = 0, walks = 0, news = 0, replaced = 0, stops = 0, waits = 0;
    integer g, off, at, near, sv, w;
    reg signed [15:0] avg [0:SIZE-1];
    reg real_c = 0, ck = 0, ck2 = 0;
    function integer sample(input integer p, input integer ch);     // point p from the trigger's window, channel ch
        integer q;
        begin
            q = ilv ? cap_at + (p >>> 1) : cap_at + p * div;
            q = (q + H) % H;
            sample = (ilv ? p[0] : ch) ? h_b[q] : h_a[q];
        end
    endfunction
    always @(negedge clk) begin
        if (w_begin && p_busy && w_mask == {AW{1'b1}}) bad("a run began under a pass");
        if (r_new) news = news + (r_ok ? 1 : 0);
        if (ck2) begin                                      // the walk's last write is in
            for (i = 0; i < pre + post; i = i + 1)
                if (copy[r_base | ((first + i[AW-1:0]) & r_mask)] !== avg[i]) begin
                    if (errors < 4) $display("word %0d: %h, want %h; count %0d place %0d div %0d two %0d ilv %0d", i,
                                             copy[r_base | ((first + i[AW-1:0]) & r_mask)], 
                                             avg[i], count, near, div, two, ilv);
                    bad("an average");
                    i = SIZE;
                end
            if (!r_ok || !r_hires || r_one !== !two || r_len != pre + post || r_base != 0 || r_place != 0 || !r_placed ||
                acq.rec_real !== real_c) bad("the record's format");
            if (acq.v_count != count) bad("AVG_COUNT");
        end
        {ck2, ck} = {ck, acq.v_done};
        if (acq.v_go) begin
            near = ($signed(acq.t_place) + 128) >>> 8;
            w = acq.trg_sub * 256 + (acq.lane_b ? 256 : 0) - acq.back;
            if ($signed(acq.t_place) - (ilv ? w : w / div) > 1 ||
                (ilv ? w : w / div) - $signed(acq.t_place) > 1) bad("the place");
            real_c = acq.real_trg;
            g = 0;
            for (k = 1; k < 6; k = k + 1) if ((1 << (k - 1)) < count + 1) g = k;
            if (g > l2) g = l2;
            if (!real_c) g = 0;
            pts = (pre + post) / (1 + two);
            for (i = 0; i < pre + post; i = i + 1) begin
                off = (two ? i / 2 : i) - pre / (1 + two) + delay / (1 + two) + near;
                sv = 256 * sample(off, two ? i % 2 : 0);
                avg[i] = g == 0 ? sv : avg[i] + ((sv - avg[i] + (1 << (g - 1))) >>> g);
            end
            replaced = replaced + (!real_c && count != 0);
            count = real_c ? count + 1 : 0;
            walks = walks + 1;
        end
    end
    task write(input [7:0] a, input [15:0] d);
        begin
            @(posedge clk) #2 {wr, wa, wd} = {1'b1, a, d};
            @(posedge clk) #2 wr = 0;
        end
    endtask
    task read(input [7:0] a, output [15:0] v);
        begin
            @(posedge clk) #2 ra = a;
            repeat (2) @(posedge clk);
            #2 v = rd;
        end
    endtask
    reg [15:0] v, mode, n0;
    integer had;
    initial begin
        #100000000 $display("FAIL avgrun: still running, state %0d, run %0d", acq.state, r);
        $finish;
    end
    initial begin
        repeat (4) @(posedge clk);
        #2 rst = 0;
        write(`R_TRG_HYST, 16'd6);
        // the whole memory written once: a first average takes the old word away again, which an x doesn't survive
        {two, div, ilv} = {32'd0, 32'd1, 32'd0};
        write(`R_ACQ_MODE, 16'h0011);
        write(`R_ACQ_DIV0, 16'd1);
        write(`R_ACQ_POST, SIZE);
        write(`R_ACQ_CMD, 16'd1);
        while (!acq.ready) @(posedge clk);
        for (r = 0; r < 150; r = r + 1) begin
            two = r % 3 == 0;
            ilv = r % 3 == 1;
            period = 60 + $unsigned($random(seed)) % 200;
            amp = r % 5 == 0 ? 1 : 1 + $unsigned($random(seed)) % 12;
            div = ilv ? 1 : 1 + $unsigned($random(seed)) % (r % 7 == 0 ? 300 : 6);
            k = r % 4 == 0 && div < 10 ? HALF : 16 + 2 * ($unsigned($random(seed)) % 60);
            pre = two ? 4 * ($unsigned($random(seed)) % (k / 4)) : 2 * ($unsigned($random(seed)) % (k / 2));
            if (r % 10 == 9) pre = 0;
            post = k - pre;
            delay = r % 6 == 5 ? 2 * ($unsigned($random(seed)) % 40) : 0;
            l2 = 1 + r % 5;
            single = r % 2;
            noisy = r % 4 == 1;
            mode = 16'h0200 | (two ? 0 : ilv ? 2 : r % 2 ? 9 : 1) | (r % 8 == 6 ? 16 : 0);
            write(`R_ACQ_MODE, mode);
            write(`R_ACQ_DIV0, div);
            write(`R_ACQ_PRE, pre);
            write(`R_ACQ_POST, post);
            write(`R_ACQ_DELAY0, delay);
            write(`R_ACQ_WAIT0, 16'd2000);
            write(`R_ACQ_WAIT1, 16'd0);
            write(`R_TRG_MODE, {13'd0, 1'b0, 1'b0, 1'b0});
            write(`R_TRG_LEVEL, 16'd0);
            write(`R_AVG_SHIFT, {7'd0, single[0], 5'd0, l2[2:0]});
            read(`R_ACQ_RECORDS, n0);
            {count, news} = 64'd0;
            p_busy = r % 5 == 2;
            write(`R_ACQ_CMD, 16'd1);
            if (p_busy) begin
                repeat (200) @(posedge clk);
                #2 if (acq.state != 3'd1) bad("no wait for the pass");
                p_busy = 0;
                waits = waits + 1;
            end
            repeat (8) @(posedge clk);
            read(`R_ACQ_STATUS, v);
            if (v[5]) bad("refused");
            if (single) begin                               // N captures and done, by itself
                for (i = 0; i < 400000 && acq.repeats; i = i + 1) @(posedge clk);
                repeat (4) @(posedge clk);
                read(`R_ACQ_STATUS, v);
                had = walks;
                if (v[3:0] != 4'hD || count != 1 << l2) bad("Single's end");
                read(`R_AVG_COUNT, v);
                if (v != count) bad("AVG_COUNT read");
                repeat (3000) @(posedge clk);
                if (walks != had) bad("a capture after Single's last");
            end else begin
                if (r % 8 == 6) begin                       // Auto: no signal for a while, then again
                    while (count < 3) @(posedge clk);
                    #2 dead = 1;
                    while (count != 0) @(posedge clk);
                    #2 dead = 0;
                end
                k = $unsigned($random(seed)) % (r % 16 == 0 ? 60 : 30000);
                repeat (k) @(posedge clk);
                read(`R_ACQ_STATUS, v);
                if (v[3]) bad("ready while it runs");
                write(`R_ACQ_CMD, 16'd2);
                repeat (3) @(posedge clk);
                for (i = 0; i < 4 * SIZE && acq.walking; i = i + 1) @(posedge clk);
                had = walks;
                stops = stops + 1;
                repeat (3000) @(posedge clk);
                if (walks != had || acq.walking) bad("captures go on after a stop");
                read(`R_ACQ_STATUS, v);
                if (v[2:0] != 0 && v[3:0] != 4'hD) bad("the state after a stop");
            end
            read(`R_ACQ_RECORDS, v);
            if (v - n0 != news || news != (count != 0 || real_c === 1'b0 && r_ok) ||
                r_ok != (news != 0)) bad("a record for each run");
            read(`R_ACQ_PLACE, v);
            if (r_ok && v != {real_c, 15'd0}) bad("ACQ_PLACE");
        end
        // refused: N 1 and 64, peak, high resolution, roll, repeat, segments, odd PRE, past half
        // the ring, interleaved at DIV 2
        write(`R_ACQ_PRE, 16'd8);
        write(`R_ACQ_POST, 16'd8);
        for (k = 0; k < 11; k = k + 1) begin
            write(`R_ACQ_DIV0, k == 9 ? 2 : 1);
            write(`R_AVG_SHIFT, k == 0 ? 0 : k == 1 ? 6 : 2);
            write(`R_ACQ_PRE, k == 7 ? 7 : 8);
            write(`R_ACQ_POST, k == 8 ? HALF : 8);
            write(`R_ACQ_MODE, 16'h0201 | (k == 2 ? 4 : k == 3 ? 32 : k == 4 ? 64 : k == 5 ? 128 : 
                                              k == 6 ? 256 : 0) ^ (k == 9 ? 3 : 0));
            had = walks;
            write(`R_ACQ_CMD, 16'd1);
            repeat (8) @(posedge clk);
            read(`R_ACQ_STATUS, v);
            if (v[5] !== (k < 10)) bad("a setting taken or refused wrongly");
            write(`R_ACQ_CMD, 16'd2);
            repeat (200) @(posedge clk);
        end
        if (walks < 1000 || replaced < 5 || stops < 50 || waits < 20) bad("too little seen");
        $display("%0d words read as they were written, %0d words wrong", m_hits, m_wrong);
        if (m_wrong != 0 || m_hits < 100) bad("a word read as it was written");
        if (errors == 0) $display("PASS avgrun (%0d captures averaged, %0d replaced it, %0d stops)", walks, replaced, stops);
        $finish;
    end
endmodule
