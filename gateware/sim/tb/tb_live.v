// Captures that follow by themselves (ACQ_MODE's REPEAT) and their picture (TRACE_CTRL's LIVE), acquire, record_port and
// traces together. Every record is whole when shown, through its pass and after a stop at any moment; ACQ_PLACE is its own
// trigger's; each frame's picture spans every record drawn since the last, so one glitch in many shows, and only once.
// All that with the sin(x)/x curve too, whose passes last longer than these short captures: every one waits for its pass.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_live;
    localparam AW = 10, SIZE = 1 << AW;
    localparam [AW-1:0] ALL = {AW{1'b1}};
    reg clk = 0, rst = 1;
    always #4 clk = !clk;
    reg               wr = 0, frame = 0, hold = 0;
    reg      [7:0]    wa = 0, ra = `R_ACQ_STATUS;
    reg      [15:0]   wd = 0;
    reg signed [7:0]  s_a = 0, s_b = 0;
    wire              we, r_ok, r_one, r_hires, r_src, r_peak, r_new, w_begin, r_wrap;
    wire              r_placed, t_req, t_gnt, t_val, o_gnt, o_val, p_busy, m_over, m_join, m_done;
    wire              r_more;
    wire signed [10:0] r_place;
    wire     [AW:0]   r_len;
    wire     [AW-1:0] waddr, first, raddr, t_addr;
    wire     [15:0]   wdata, rdata, rd_acq, rd_trc, below, rd_m, m_al, m_ah, m_bl, m_bh;
    wire     [8:0]    r_unit;
    wire              m_go, m_take, m_ea, m_eb;
    wire     [AW-1:0] r_mask, r_base, w_mask, w_base, p_mask, p_base;
    acquire #(.AW(AW)) acq (.clk(clk), .gen_cycle(1'b0), .v_gnt(1'b0), .v_val(1'b0), .rdata(16'd0),
                            .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(1'b0), .rd_busy(1'b0),
                            .p_busy(p_busy), .p_mask(p_mask), .p_base(p_base), .rd(rd_acq), .s_a(s_a), .s_b(s_b),
                            .we(we), .waddr(waddr), .wdata(wdata), .first(first),
                            .rec_ok(r_ok), .rec_mask(r_mask), .rec_base(r_base), .rec_one(r_one),
                            .rec_hires(r_hires), .rec_src(r_src), .rec_peak(r_peak), .rec_len(r_len), .rec_new(r_new),
                            .rec_wrap(r_wrap), .w_begin(w_begin), .w_mask(w_mask), .w_base(w_base),
                            .rec_place(r_place), .rec_placed(r_placed), .rec_unit(r_unit),
                            .more_to_come(r_more));
    record_mem #(.AW(AW)) mem (.clk(clk), .we(we), .waddr(waddr), .wdata(wdata), .raddr(raddr), .rdata(rdata));
    record_port #(.AW(AW)) port_r (.clk(clk), .c_req(1'b0), .c_addr({AW{1'b0}}),
                                   .a_req(1'b0), .a_addr({AW{1'b0}}), .a_gnt(o_gnt), .a_val(o_val),
                                   .b_req(t_req), .b_addr(t_addr), .b_gnt(t_gnt), .b_val(t_val), .a_mask(r_mask),
                                   .a_base(r_base), .b_mask(p_mask), .b_base(p_base), .raddr(raddr));
    wire integer      m_wrong, m_hits;        // words read unlike the memory's; reads at a word being written
    record_watch #(.AW(AW)) watch (.clk(clk), .asked(t_gnt), .we(we), .waddr(waddr), .wdata(wdata), .raddr(raddr),
                                   .rdata(rdata), .wrong(m_wrong), .hits(m_hits));
    traces #(.AW(AW)) trc (.clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(1'b0), .rd(rd_trc),
                           .frame(frame), .x(9'd0), .y(8'd0), .on(1'b1), .sx(9'd0), .sy(8'd0), .s_below(), .hold(hold),
                           .c_ch1(16'd1), .c_ch2(16'd2), .c_dot(16'd4), .c_edge(16'd3), .c_ref(16'd5), .first(first),
                           .shown(r_ok), .r_mask(r_mask), .r_base(r_base), .rec_new(r_new), .rec_place(r_place),
                           .rec_placed(r_placed), .more(r_more), .w_begin(w_begin), .w_mask(w_mask), .w_base(w_base),
                           .p_busy(p_busy), .p_mask(p_mask), .p_base(p_base), .len(r_len), .wrap(r_wrap),
                           .one(r_one), .hires(r_hires), .peak(r_peak), .src(r_src), .req(t_req), .addr(t_addr),
                           .gnt(t_gnt), .val(t_val), .rdata(rdata), .below(below), .m_go(m_go), .m_take(m_take),
                           .m_ea(m_ea), .m_eb(m_eb), .m_al(m_al), .m_ah(m_ah), .m_bl(m_bl), .m_bh(m_bh),
                           .m_over(m_over), .m_join(m_join), .m_done(m_done));
    meas mz (.clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(1'b0), .rd(rd_m), .go(m_go),
             .unit(r_unit), .take(m_take), .ea(m_ea), .eb(m_eb), .al(m_al), .ah(m_ah), .bl(m_bl), .bh(m_bh),
             .over(m_over), .with_prev(m_join), .done(m_done), .hyst(8'd12), .s_a(s_a), .s_b(s_b));
    wire integer      lost, curves, longest;    // trace_sinc's values the engine missed; passes with it, in clocks
    curve_watch cw (.clk(clk), .busy(trc.busy), .curve(trc.cols.f_sinc), .done(trc.done), .v(trc.cols.s_v),
                    .hv(trc.cols.hv), .hpop(trc.cols.hpop), .lost(lost), .passes(curves), .longest(longest));

    integer errors = 0, seed = 11;
    // ---- the signal: noise that crosses the trigger level (flat 0), or one level a capture, a few with a glitch's
    reg              flat = 0;
    reg signed [7:0] level = 0, next = 0;
    integer          odd = 0;               // the next capture but this many has the glitch's level
    reg              glitched = 0;
    always @(posedge clk) #0.5 begin
        if (flat) begin
            if (acq.state == 3'd1 && acq.prep == 3'd6) begin        // PREP: 7 clocks before its first sample
                level <= odd == 1 ? 8'sd90 : -8'sd10 + ($unsigned($random(seed)) % 3);
                if (odd == 1) glitched <= 1;
                if (odd != 0) odd <= odd - 1;
            end
            {s_a, s_b} <= {2{level}};
        end else begin
            s_a <= $random(seed);
            s_b <= $random(seed);
        end
    end
    // ---- what each address holds: the capture that wrote it, and its how many-th word
    integer tag [0:SIZE-1], nth [0:SIZE-1];
    reg     done_at [0:65535], owned [0:65535];    // each capture's: it completed; a pass of its own ended whole
    integer q;
    initial for (q = 0; q < 65536; q = q + 1) {done_at[q], owned[q]} = 2'b00;
    integer id = 0, word = 0, shown_id = -1, ready_n = 0, k, n;
    integer lat_sub, lat_per, want_place = 0;
    reg     real_w = 0;
    initial for (k = 0; k < SIZE; k = k + 1) {tag[k], nth[k]} = {-32'd1, 32'd0};
    always @(posedge clk) begin
        if (w_begin) begin
            id = id + 1;
            word = 0;
        end
        if (we) begin
            tag[waddr] = id;
            nth[waddr] = word;
            word = word + 1;
        end
        if (acq.ready && !acq.ready_d) begin            // the place by the formula, from SUB and FRAC as they stand
            ready_n = ready_n + 1;
            shown_id = id;
            done_at[id[15:0]] = 1'b1;
            lat_sub = acq.trg_sub * 256 + (acq.lane_b ? 256 : 0) - acq.back;
            lat_per = (acq.peak || (acq.hires && !acq.one)) ? 2 * acq.div : acq.div;
            want_place = lat_sub / lat_per;
            real_w = acq.real_trg;
        end
    end
    task bad(input [8*60:1] what);
        begin
            errors = errors + 1;
            if (errors < 12) $display("FAIL live: %0s (%0t)", what, $time);
        end
    endtask
    // The shown record: every word of one capture, in order
    task whole(input [8*60:1] what);
        integer i, ad, t0, n0;
        begin
            for (i = 0; i < r_len; i = i + 1) begin
                ad = r_base | ((first + i) & r_mask);
                if (i == 0) {t0, n0} = {tag[ad], nth[ad]};
                else if (tag[ad] != t0 || nth[ad] != n0 + i) begin
                    bad(what);
                    i = r_len;
                end
            end
            if (t0 != shown_id) bad({what, ": not the last capture's"});
        end
    endtask
    reg placed_d = 0, busy_d = 0;
    integer placed_n = 0, real_n = 0, forced_n = 0, places = 0;
    always @(negedge clk) begin                         // between the edges: everything settled
        if (r_placed && !placed_d && !rst) begin
            placed_n = placed_n + 1;
            if (r_place !== want_place[10:0] || acq.rec_real !== real_w) begin
                $display("place %0d, want %0d (DIV %0d)", r_place, want_place, acq.div);
                bad("the trigger's place");
            end
            if (real_w) real_n = real_n + 1;
            else forced_n = forced_n + 1;
            whole("a record as it completes");
        end
        // the words a pass reads belong to one capture until its end
        if (trc.busy && w_begin && p_mask != ALL && ((w_base ^ p_base) & ~w_mask & ~p_mask) == 0) bad("a capture writes what a pass reads");
        placed_d = r_placed;
    end

    // No capture waits for the pass that draws a record again: a new record ends it
    integer held = 0, held_most = 0, dropped = 0;
    always @(negedge clk) begin
        held = acq.waiting && trc.busy && trc.p_again ? held + 1 : 0;
        if (held > held_most) held_most = held;
        if (trc.drop && trc.busy) dropped = dropped + 1;
    end

    // A count in points goes with its record: from its settings to the levels of the set its pass gave
    integer u_next = 256, u_run = 256, u_rec = 256, u_pass = 256, u_pub = 256, u_sets = 0, u_changes = 0, u_pn = 0;
    reg     u_chk = 0;
    integer u_age = 1000, u_least = 1000;       // clocks from a set to the next point judged by it: its levels take 5
    always @(negedge clk) begin
        if (u_chk) begin
            if (mz.ch_a.lv_unit !== u_pub[8:0]) bad("the levels' unit is another record's");
            u_sets = u_sets + 1;
        end
        if (m_done && m_go) bad("a pass begins as a set is published");     // it would clear rows not yet copied
        u_chk = m_done && mz.ch_a.n != 0;
        u_age = m_done ? 0 : u_age + 1;
        if ((mz.ch_a.v || mz.ch_b.v) && u_age < u_least) u_least = u_age;
        if (u_chk) begin
            u_pub = u_pass;
            if (u_pub != u_pn) u_changes = u_changes + 1;
            u_pn = u_pub;
        end
        if (r_new) u_rec = u_run;
        if (m_go) u_pass = u_rec;
        if (acq.start) u_run = u_next;
    end

    // The published extremes: over every pass of the picture shown, each channel's; MAX and MIN over its last one's
    reg signed [15:0] x_hi [0:1], x_lo [0:1];
    integer           x_n = 0, x_more = 0, x_c;
    integer           x_chk = 0;                // clocks from a swap to its set in the shown bank
    reg        [63:0] x_want, x_a, x_b;         // each channel's {MIN, MAX}, {FMIN, FMAX} as meas.v's port reads them
    task x_join(input integer c, input signed [15:0] h, input signed [15:0] l);
        begin
            if (x_n == 0 || h > x_hi[c]) x_hi[c] = h;
            if (x_n == 0 || l < x_lo[c]) x_lo[c] = l;
        end
    endtask
    always @(negedge clk) begin
        if (x_chk == 1) begin
            x_a = {mz.ch_a.set[{mz.bank, 3'd0}][31:0], mz.ch_a.set[{mz.bank, 3'd6}][47:16]};
            x_b = {32'd0, mz.ch_b.set[{mz.bank, 3'd6}][47:16]};
            if ({x_a[15:0], x_a[31:16], x_b[15:0], x_b[31:16]} !== x_want) bad("a picture's extremes");
            if (x_a[31:0] != x_a[63:32]) x_more = x_more + 1;
        end
        x_chk = trc.swap ? 8 : x_chk > 0 ? x_chk - 1 : 0;
        if (trc.fin && (trc.fresh || !trc.p_live)) begin
            if (!trc.p_live) x_n = 0;
            x_join(0, mz.ch_a.mx, mz.ch_a.mn);
            x_join(1, mz.ch_b.mx, mz.ch_b.mn);
            x_n = x_n + 1;
        end
        if (trc.was_busy && !trc.busy && !trc.done && !trc.p_again) x_n = 0;       // a pass whose record went drops the picture
        if (trc.swap) begin
            x_want = {x_hi[0], x_lo[0], x_hi[1], x_lo[1]};
            x_n = 0;
        end
        if (wr && wa == `R_TRACE_CTRL && !(trc.gather && !wd[8])) x_n = 0;
    end

    // ---- the picture: what each bank swap shows against the records drawn since the last
    integer lo = 1000, hi = -1000, p_val = 0, drawn_n = 0, flips = 0, passes = 0, seen_glitch = 0, most = 0, i;
    integer period = 4000, t = 0, p_id = -1, own_id = -1, own_n = 0, o0;
    reg     chk = 0, was_fin = 0;
    integer c_lo, c_hi, c_last, alone = 0;
    reg     c_chk = 0, crv = 0;             // crv: TRACE_INTERP on
    reg [15:0] e;
    always @(negedge clk) begin
        if (c_chk && !trc.swap) begin                   // the clock after a swap
            for (i = 0; i < 300; i = i + 1) begin
                e = trc.layer.front ? trc.layer.a1[i] : trc.layer.a0[i];
                if (e !== {8'd118 - c_hi[7:0], 8'd120 - c_lo[7:0]}) begin
                    if (errors < 4) $display("column %0d rows %0d-%0d, levels %0d to %0d", i, e[15:8], e[7:0], c_lo, c_hi);
                    bad("a frame's picture");
                    i = 300;
                end
            end
            for (i = 0; i < 300; i = i + 1) begin       // the last capture's rows alone, CH2's in the points' spare words
                e = i < 212 ? (trc.layer.front ? trc.pts.b0[511 - i] : trc.pts.b1[511 - i]) :
                              (trc.layer.front ? trc.pts.a0[i + 128] : trc.pts.a1[i + 128]);
                if (!trc.l_ok || trc.layer.la[i] !== {8'd118 - c_last[7:0], 8'd120 - c_last[7:0]} ||
                    e !== trc.layer.la[i]) begin
                    bad("the last capture's rows");
                    i = 300;
                end
            end
            if (c_lo != c_hi) alone = alone + 1;
            if (c_hi == 90) seen_glitch = seen_glitch + 1;
        end
        c_chk = c_chk && trc.swap;
        if (trc.begins) begin
            p_val = $signed(mem_at(first));
            p_id = shown_id;
            passes = passes + 1;
        end
        if (trc.fin && trc.p_live && trc.fresh && !trc.p_again && p_id != own_id) begin    // a record's own pass, whole
            own_n = own_n + 1;
            own_id = p_id;
            if (p_id >= 0) owned[p_id[15:0]] = 1'b1;
        end
        if (trc.fin && trc.p_live && trc.fresh) begin
            lo = p_val < lo ? p_val : lo;
            hi = p_val > hi ? p_val : hi;
            drawn_n = drawn_n + 1;
        end
        if (trc.flip && flat) begin
            {c_lo, c_hi, c_chk, c_last} = {lo, hi, 1'b1, p_val};
            // stopped: a third pass may close it
            if (t > (crv ? 48000 : r_more ? 1500 : 1800)) bad("a swap past the blanking");
            flips = flips + 1;
            if (hold) bad("a swap while the picture is held");
            most = drawn_n > most ? drawn_n : most;
            {lo, hi, drawn_n} = {32'sd1000, -32'sd1000, 32'd0};
        end
        if (wr && wa == `R_TRACE_CTRL && !(trc.gather && !wd[8])) {lo, hi, drawn_n} = {32'sd1000, -32'sd1000, 32'd0};
    end
    // a record's first word's lane A, as the bench saw it written
    reg [15:0] copy [0:SIZE-1];
    always @(posedge clk) if (we) copy[waddr] = wdata;
    function [7:0] mem_at(input [AW-1:0] f);
        mem_at = copy[r_base | (f & r_mask)];
    endfunction

        always @(posedge clk) #1 begin
        t <= t + 1 >= period ? 0 : t + 1;
        frame <= t == 0;
    end
    reg [15:0] v;
    task write(input [7:0] a, input [15:0] d);
        begin
            @(posedge clk) #1 {wr, wa, wd} = {1'b1, a, d};
            @(posedge clk) #1 wr = 0;
        end
    endtask
    task read(input [7:0] a, output [15:0] v);
        begin
            @(posedge clk) #1 ra = a;
            repeat (2) @(posedge clk);
            #1 v = rd_acq | rd_trc;
            ra = `R_ACQ_STATUS;
        end
    endtask
    task go(input [15:0] mode, input [15:0] div, input [15:0] pre, input [15:0] post, input [15:0] w);
        begin
            write(`R_ACQ_MODE, mode);
            write(`R_ACQ_DIV0, div);
            u_next = mode[5] && (mode[1:0] == 2'd1 ? div : 2 * div) < 256 ? (mode[1:0] == 2'd1 ? div : 2 * div) : 256;
            write(`R_ACQ_PRE, pre);
            write(`R_ACQ_POST, post);
            write(`R_ACQ_WAIT0, w);
            write(`R_ACQ_WAIT1, 16'd0);
            repeat (3) @(posedge clk);
            write(`R_ACQ_CMD, 16'd1);
        end
    endtask
    // A stop, and what a driver then reads: no capture under way, the last record whole, its count and place
    task stop;
        integer had;
        begin
            write(`R_ACQ_CMD, 16'd2);
            repeat (60) @(posedge clk);
            read(`R_ACQ_STATUS, v);
            if (v[2:0] != 3'd0 && v[2:0] != 3'd5) bad("captures go on after a stop");
            had = ready_n;
            if (r_ok) whole("the record after a stop");
            read(`R_ACQ_RECORDS, v);
            if (v !== placed_n[15:0] || placed_n != ready_n) bad("ACQ_RECORDS after a stop");
            read(`R_ACQ_PLACE, v);
            if (r_ok && v !== {real_w, 4'd0, want_place[10:0]}) bad("ACQ_PLACE after a stop");
            repeat (3000) @(posedge clk);
            if (ready_n != had) bad("a record came after a stop");
        end
    endtask
    integer m, r, d, n0, p0, s0, g;
    // 24 frames of p clocks, a glitch in one capture of each second one's: every record in its picture, at least least in one
    task pictures(input integer p, input integer least);
        begin
            period = p;
            repeat (3 * period) @(posedge clk);
            {n0, p0, s0, o0} = {ready_n, passes, flips, own_n};
            most = 0;
            for (k = 0; k < 12; k = k + 1) begin
                glitched = 0;
                g = seen_glitch;
                odd = 2 + k % (least / 2);
                repeat (2 * period) @(posedge clk);
                if (!glitched || seen_glitch != g + 1) bad("a glitch in one capture: not in one picture");
            end
            // a frame's records all in its picture: none completed without its pass
            if (own_n - o0 < ready_n - n0 - 2 || flips - s0 < 23 || most < least) begin
                $display("%0d records with a pass of their own of %0d, %0d pictures, %0d records in one at most", own_n - o0,
                         ready_n - n0, flips - s0, most);
                bad("records without their pass");
            end
            $display("%0d records drawn in %0d pictures (%0d passes), up to %0d in one", own_n - o0, flips - s0, passes - p0, most);
        end
    endtask
    integer twice = 0, unowned = 0, stops;
    reg [15:0] mode;
    initial begin
        #600000000 $display("FAIL live: still running at 600 ms: state %0d", acq.state);
        $finish;
    end
    initial begin
        stops = $test$plusargs("short") ? 50 : 400;    // under Icarus
        repeat (4) @(posedge clk);
        #1 rst = 0;
        repeat (4) @(posedge clk);
        // refused: roll, more than half the ring, DIV 256, interleaved with a divider
        for (k = 0; k < 4; k = k + 1) begin
            go(k == 0 ? 16'h00C0 : k == 3 ? 16'h0082 : 16'h0080, k == 2 ? 16'd256 : k == 3 ? 16'd2 : 16'd1, 16'd8,
               k == 1 ? 16'd600 : 16'd8, 16'd10);
            repeat (4) @(posedge clk);
            read(`R_ACQ_STATUS, v);
            if (!v[5] || acq.state != 3'd0) bad("a setting REPEAT can't do was taken");
        end
        // every format under noise, stopped at random moments; the last of each run counted, whole, its trigger its own
        write(`R_TRACE_STEP, 16'h01B5);
        write(`R_TRACE_CTRL, 16'h0083);
        for (r = 0; r < 300; r = r + 1) begin
            crv = r >= 240;
            if (r == 240) begin                         // a point a column at most, or it would draw lines
                write(`R_TRACE_INTERP, 16'd1);
                write(`R_TRACE_STEP, 16'h0060);
                write(`R_TRACE_CTRL, 16'h0083);
            end
            m = r % 8;
            mode = m == 0 ? 16'h00 : m == 1 ? 16'h01 : m == 2 ? 16'h02 : m == 3 ? 16'h04 : m == 4 ? 16'h05 :
                   m == 5 ? 16'h20 : m == 6 ? 16'h21 : 16'h09;
            d = m == 2 ? 1 : r % 5 == 4 ? 200 + $unsigned($random(seed)) % 56 : 1 + $unsigned($random(seed)) % 9;
            n = d > 9 ? 16 : r % 3 == 0 ? 512 : 64 + 2 * ($unsigned($random(seed)) % 200);
            k = 2 * ($unsigned($random(seed)) % (n / 2));
            write(`R_TRG_LEVEL, $unsigned($random(seed)) % 60);
            write(`R_TRG_MODE, r % 4);
            write(`R_ACQ_DELAY0, r % 7 == 6 ? 16'd40 : 16'd0);
            n0 = ready_n;
            go(mode | 16'h0080 | (r % 2 ? 16'h10 : 16'h0), d, k, n - k, r % 6 == 1 ? 16'd0 : 16'd400);
            g = 200 + $unsigned($random(seed)) % (crv ? 45000 : 6000);
            repeat (g) @(posedge clk);
            if (g > (crv ? 40000 : 3000) && d < 4 && n < 200 && r % 2 && ready_n < n0 + 2) bad("no captures after the first");
            stop;
        end
        write(`R_ACQ_DELAY0, 16'd0);
        write(`R_TRACE_INTERP, 16'd0);
        write(`R_TRACE_CTRL, 16'h0083);
        crv = 0;
        // a stop in each of the clocks around a completion: before the fraction and the last words are in, as the next
        // capture starts, and as the place comes
        for (k = 0; k < 96; k = k + 1) begin
            go(k < 48 ? 16'h0080 : 16'h00A0, 16'd1, 16'd10, 16'd2, 16'd0);
            for (g = 0; g < 2; g = g + 1) begin
                while (acq.state == 3'd5) @(posedge clk);
                while (acq.state != 3'd5) @(posedge clk);
            end
            repeat (k % 48) @(posedge clk);
            stop;
        end
        // one level a capture, auto: the pictures, with one glitched capture now and then
        write(`R_TRG_LEVEL, 16'd127);
        write(`R_TRACE_STEP, 16'h00D5);                 // 250 of 256 points
        write(`R_TRACE_CTRL, 16'h0083);
        flat = 1;
        go(16'h0090, 16'd1, 16'd100, 16'd156, 16'd0);
        pictures(9000, 15);
        // the same with the curve; then stops about a frame's last pass
        write(`R_TRACE_INTERP, 16'd1);
        write(`R_TRACE_CTRL, 16'h0083);
        crv = 1;
        pictures(60000, 4);
        for (k = 0; k < 12; k = k + 1) begin
            period = 50000;
            repeat (period) @(posedge clk);
            n0 = id;
            while (t != period - 1) @(posedge clk);
            repeat (k * 3900) @(posedge clk);
            s0 = flips;
            write(`R_ACQ_CMD, 16'd2);
            repeat (2 * period) @(posedge clk);
            if (flips > s0 + 1) bad("a second picture after a stop, with the curve");
            for (g = n0 + 1; g < id; g = g + 1) if (done_at[g] && !owned[g]) bad("a record without its pass, with the curve");
            if (drawn_n != 0) bad("a record in no picture after a stop, with the curve");
            write(`R_TRACE_CTRL, 16'h0083);
            go(16'h0090, k % 2 ? 16'd200 : 16'd1, 16'd100, 16'd156, 16'd0);
        end
        write(`R_ACQ_CMD, 16'd2);
        repeat (50000) @(posedge clk);
        write(`R_TRACE_INTERP, 16'd0);
        write(`R_TRACE_CTRL, 16'h0083);
        crv = 0;
        go(16'h0090, 16'd1, 16'd100, 16'd156, 16'd0);
        period = 9000;
        repeat (3 * period) @(posedge clk);
        // the view written at random moments: no picture mixes two (checked at each swap); held by the read-back
        for (k = 0; k < 40; k = k + 1) begin
            repeat ($unsigned($random(seed)) % 2000) @(posedge clk);
            write(`R_TRACE_CTRL, 16'h0083);
            if (k % 8 == 7) begin
                #1 hold = 1;
                repeat (2 * period) @(posedge clk);
                if (trc.busy) bad("a pass while the picture is held");
                #1 hold = 0;
                s0 = flips;
                repeat (2 * period + 1000) @(posedge clk);
                if (flips < s0 + 1) bad("no picture after the hold");
                read(`R_TRACE_CTRL, v);
                if (v[7:5] != 3'b111) bad("TRACE_CTRL after a swap");
            end
        end
        // stopped: the next frame draws the last record alone
        for (k = 0; k < 10; k = k + 1) begin
            if (k > 0) begin
                write(`R_TRACE_CTRL, 16'h0083);
                write(`R_ACQ_CMD, 16'd1);
                repeat (5000 + $unsigned($random(seed)) % 9000) @(posedge clk);
            end
            stop;
            // LIVE left on: one more picture at most, with every record to the last, and it stays
            s0 = flips;
            repeat (2 * period) @(posedge clk);
            read(`R_TRACE_CTRL, v);
            if (flips > s0 + 1 || drawn_n != 0 || v[7:0] !== 8'hE3) bad("the picture after a stop");
            s0 = flips;
            repeat (2 * period) @(posedge clk);
            if (flips != s0 || trc.busy) bad("a kept picture changed");
            write(`R_TRACE_CTRL, 16'h0003);
            repeat (2 * period) @(posedge clk);
            e = trc.layer.front ? trc.layer.a1[200] : trc.layer.a0[200];
            p_val = $signed(mem_at(first));
            read(`R_TRACE_CTRL, v);
            if (!v[6] || e !== {8'd118 - p_val[7:0], 8'd120 - p_val[7:0]}) bad("the stopped picture");
        end
        // A stop at any moment about a frame's last pass: one picture at most follows it, with every record since the last
        // change; captures slower than a pass (the one drawn again) and faster (one waits behind it)
        for (k = 0; k < stops; k = k + 1) begin
            write(`R_TRACE_CTRL, 16'h0083);
            go(16'h0090, k % 2 ? 16'd3 : 16'd1, 16'd100, 16'd156, 16'd0);
            repeat (2 * period) @(posedge clk);
            n0 = id;
            while (t != period - 1) @(posedge clk);
            repeat (k * 1600 / stops) @(posedge clk);
            s0 = flips;
            write(`R_ACQ_CMD, 16'd2);
            repeat (3 * period) @(posedge clk);
            if (flips > s0 + 1) twice = twice + 1;
            for (g = n0 + 1; g < id; g = g + 1) unowned = unowned + (done_at[g] && !owned[g]);
            if (drawn_n != 0) bad("a record in no picture after a stop");
        end
        $display("%0d of %0d stops with a second picture; %0d passes ended by a new record, %0d clocks' wait at most; %0d records without a pass of their own",
                 twice, stops, dropped, held_most, unowned);
        if (twice != 0) bad("a second picture after a stop");
        if (unowned != 0) bad("records without their pass, about stops");
        if (held_most > 16 || dropped < 20) bad("a capture waited for a pass drawn again");
        // Show: All: five segments, each shown and drawn over the last for longer than a frame, swapped in as one picture
        write(`R_TRACE_STEP, 16'h0050);                 // 94 of 100 points
        write(`R_SEG_SETUP, 16'h0005);
        for (k = 0; k < 4; k = k + 1) begin
            write(`R_TRACE_CTRL, 16'h0083);
            if (k == 2) odd = 3;                        // the third has the glitch's level
            go(16'h0100, 16'd1, 16'd40, 16'd60, 16'd0);
            for (m = 0; m < 5; m = m + 1) begin
                repeat (300) @(posedge clk);
                write(`R_ACQ_CMD, 16'd4);
            end
            repeat (2 * period) @(posedge clk);
            write(`R_TRACE_CTRL, 16'h0183);
            s0 = flips;
            for (m = 0; m < 5; m = m + 1) begin
                write(`R_SEG_FIRST, copy[SIZE - 8 * (m + 1)]);
                write(`R_SEG_PLACE, 16'h8000);
                write(`R_SEG_SHOW, m);
                read(`R_TRACE_CTRL, v);
                for (g = 0; v[4] && g < 5000; g = g + 1) read(`R_TRACE_CTRL, v);
                if (drawn_n != m + 1 || v[15:0] !== 16'h01A3) begin
                    $display("%0d of %0d drawn, TRACE_CTRL %h", drawn_n, m + 1, v);
                    bad("a segment not gathered");
                end
                repeat (k < 3 ? period / 3 : 2 * period) @(posedge clk);
            end
            if (flips != s0) bad("a swap while gathering");
            write(`R_TRACE_CTRL, 16'h0083);
            repeat (period + 100) @(posedge clk);
            read(`R_TRACE_CTRL, v);
            if (flips != s0 + 1 || v[15:0] !== 16'h00E3) bad("the gathered picture");
            repeat (2 * period) @(posedge clk);
            if (flips != s0 + 1) bad("the gathered picture didn't stay");
        end
        $display("%0d pictures' extremes past their last record's", x_more);
        if (x_more < 100) bad("too few pictures with wider extremes");
        $display("%0d clocks at least from a set to the next point", u_least);
        if (u_least < 8) bad("a point came before its levels");
        if (u_sets < 100 || u_changes < 20) begin
            $display("%0d sets, the unit changed %0d times", u_sets, u_changes);
            bad("too few sets to judge the unit by");
        end
        if (alone < 20) bad("too few pictures of more than their last capture");
        if (real_n < 200 || forced_n < 200) bad("too few triggered or timed records");
        $display("%0d words read as they were written, %0d words wrong", m_hits, m_wrong);
        if (m_wrong != 0) bad("a word read as it was written");
        $display("%0d passes with the curve, %0d clocks the longest", curves, longest);
        if (lost != 0 || curves < 150 || longest >= 16384) bad("the curve's values lost, or its passes too long");
        if (errors == 0) $display("PASS live (%0d records, %0d by a trigger, %0d pictures)", ready_n, real_n, flips);
        $finish;
    end
endmodule
