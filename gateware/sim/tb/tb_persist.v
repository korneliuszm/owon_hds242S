// TRACE_PERSIST: the rows each column has reached, under the traces and the graticule at half their brightness. Random
// records, one a frame and several (LIVE), views moved, cleared, switched off and on and read back at random moments,
// against a model fed from the bank shown: every pixel of the panel, and the read-back's; every second view with the curve. A clear takes the next picture
// of the view applied alone: nothing of the view before it, nor of a wipe the read-back cut short.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_persist;
    localparam AW = 10;
    localparam [15:0] C1 = 16'hF81F, C2 = 16'h07E0, C1D = 16'h780F, C2D = 16'h03E0;
    reg               clk = 0, rst = 1;
    always #4 clk = !clk;
    reg               we = 0, wr = 0, frame = 0, hold = 0, rec_new = 0;
    reg      [AW-1:0] waddr = 0;
    reg      [15:0]   wdata = 0, wd = 0;
    reg      [7:0]    wa = 0, ra = 0;
    reg      [8:0]    x = 0, sx = 0;
    reg      [7:0]    y = 8'd250, sy = 0;
    wire     [AW-1:0] raddr, t_addr;
    wire     [15:0]   rdata, rd, below, s_below;
    wire              t_req, t_gnt, t_val, o_gnt, o_val;
    wire     [AW-1:0] p_mask, p_base;
    record_mem #(.AW(AW)) mem (.clk(clk), .we(we), .waddr(waddr), .wdata(wdata), .raddr(raddr), .rdata(rdata));
    record_port #(.AW(AW)) port_r (.clk(clk), .c_req(1'b0), .c_addr({AW{1'b0}}),
                                   .a_req(1'b0), .a_addr({AW{1'b0}}), .a_gnt(o_gnt), .a_val(o_val),
                                   .b_req(t_req), .b_addr(t_addr), .b_gnt(t_gnt), .b_val(t_val), .a_mask({AW{1'b1}}),
                                   .a_base({AW{1'b0}}), .b_mask(p_mask), .b_base(p_base), .raddr(raddr));
    traces #(.AW(AW)) trc (.clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(1'b0), .rd(rd),
                           .frame(frame), .x(x), .y(y), .on(1'b1), .sx(sx), .sy(sy), .s_below(s_below), .hold(hold),
                           .c_ch1(C1), .c_ch2(C2), .c_dot(16'd4), .c_edge(16'd3), .c_ref(16'd5), .first({AW{1'b0}}),
                           .shown(1'b1), .r_mask({AW{1'b1}}), .r_base({AW{1'b0}}), .rec_new(rec_new), .rec_place(11'sd0),
                           .rec_placed(1'b1), .more(1'b1), .w_begin(1'b0), .w_mask({AW{1'b1}}), .w_base({AW{1'b0}}), .p_mask(p_mask),
                           .p_base(p_base), .len(11'd1024), .wrap(1'b0), .one(1'b0), .hires(1'b0), .peak(1'b0),
                           .src(1'b0), .req(t_req), .addr(t_addr), .gnt(t_gnt), .val(t_val), .rdata(rdata),
                           .below(below));

    wire integer      lost, curves, longest;    // trace_sinc's values the engine missed; passes with it, in clocks
    curve_watch cw (.clk(clk), .busy(trc.busy), .curve(trc.cols.f_sinc), .done(trc.done), .v(trc.cols.s_v),
                    .hv(trc.cols.hv), .hpop(trc.cols.hpop), .lost(lost), .passes(curves), .longest(longest));
    integer errors = 0, lull = 0, views = 0, seed = 5, frames = 0, checked = 0, banded = 0, dimmed = 0, wipes = 0, cut = 0, k, c, n;
    task bad(input [8*60:1] what);
        begin
            errors = errors + 1;
            if (errors < 12) $display("FAIL persist: %0s, frame %0d x %0d y %0d (%0t)", what, frames, x, y, $time);
        end
    endtask

    // ---- the model ----
    reg  [15:0] m_a [0:299], m_b [0:299], grat [0:76799];
    reg         m_on = 0, m_clr = 0, m_wipe = 0, row_held = 0, have_grat = 0, dirty = 1, grid = 1;
    reg  [15:0] sa, sb;
    function [15:0] both(input [15:0] p, input [15:0] q);
        both = {p[15:8] < q[15:8] ? p[15:8] : q[15:8], p[7:0] > q[7:0] ? p[7:0] : q[7:0]};
    endfunction
    function in_span(input [15:0] q, input integer r);
        in_span = r >= q[15:8] && r <= q[7:0];
    endfunction
    function [15:0] want(input integer px, input integer py, input band);
        integer i;
        reg [15:0] qa, qb, la, lb;
        reg        l;
        begin
            i = px - 11;
            want = grid ? grat[py * 320 + px] : 16'd0;
            if (i >= 0 && i < 300 && py >= 20 && py < 220) begin
                qa = trc.layer.front ? trc.layer.a1[i] : trc.layer.a0[i];
                qb = trc.layer.front ? trc.layer.b1[i] : trc.layer.b0[i];
                l = trc.l_ok;                           // the last capture's rows bright, the joined ones dim behind
                la = l ? trc.layer.la[i] : qa;
                lb = !l ? qb : i < 212 ? (trc.layer.front ? trc.pts.b0[511 - i] : trc.pts.b1[511 - i]) :
                                         (trc.layer.front ? trc.pts.a0[i + 128] : trc.pts.a1[i + 128]);
                if (in_span(la, py)) want = C1;
                else if (in_span(lb, py)) want = C2;
                else if (want == 16'd0 && (band && in_span(m_a[i], py) || l && in_span(qa, py))) want = C1D;
                else if (want == 16'd0 && (band && in_span(m_b[i], py) || l && in_span(qb, py))) want = C2D;
            end
        end
    endfunction

    // ---- the panel: rows 240-247, the frame's start, 248-255, the picture; a move every 6 clocks ----
    reg go = 0;
    integer ph = 0;
    always @(posedge clk) if (go) begin
        #1;
        frame = 0;
        if (lull != 0) lull = lull - 1;
        else if (ph == 5) begin
            if (y < 8'd240 && x < 9'd320) begin
                if (!have_grat) grat[y * 320 + x] = below;
                else if (!dirty) begin
                    if (below !== want({23'd0, x}, {24'd0, y}, m_on && !m_clr)) begin
                        if (errors < 4) $display("px %h, not %h", below, want({23'd0, x}, {24'd0, y}, m_on && !m_clr));
                        bad("a pixel");
                    end
                    if (below == C1D || below == C2D) banded = banded + 1;
                    if ((below == C1D || below == C2D) && !m_on) dimmed = dimmed + 1;
                end
            end
            // row 0 takes the picture alone if a clear waits and the picture is of the view applied
            if (y == 8'd0 && x == 9'd0) begin
                m_wipe = m_clr && trc.drawn && !hold;
                if (m_wipe) {m_clr, dirty} = 2'b01;
            end
            if (x == 9'd0) row_held = hold;
            row_held = row_held || hold;
            if (x == 9'd318 && y < 8'd240) begin
                if (m_wipe && row_held) begin
                    m_clr = 1;
                    cut = cut + 1;
                end else if (m_on && !row_held && (m_wipe || !m_clr))
                    for (c = 0; c < 300; c = c + 1) begin
                        sa = trc.layer.front ? trc.layer.a1[c] : trc.layer.a0[c];
                        sb = trc.layer.front ? trc.layer.b1[c] : trc.layer.b0[c];
                        m_a[c] = m_wipe ? sa : both(m_a[c], sa);
                        m_b[c] = m_wipe ? sb : both(m_b[c], sb);
                    end
                if (m_wipe) begin
                    if (!m_clr) wipes = wipes + 1;
                    dirty = 0;
                end
                m_wipe = 0;
            end
            ph = 0;
            if (x == 9'd325) begin
                x = -9'd6;
                if (y == 8'd239) begin
                    frames = frames + 1;
                    if (!dirty) checked = checked + 1;
                end
                y = y == 8'd239 ? 8'd247 : y + 8'd1;
                if (y == 8'd249) begin                      // the blanking's true length, where the curve needs it
                    frame = 1;
                    lull = trc.sinc ? 60000 : 0;
                end
                if (y == 8'd0) dirty = !have_grat;
            end else x = x + 9'd1;
        end else ph = ph + 1;
    end

    // ---- the MCU and the records ----
    task write(input [7:0] a, input [15:0] d);
        begin
            @(posedge clk) #2 {wr, wa, wd} = {1'b1, a, d};
            @(posedge clk) #2 wr = 0;
            @(posedge clk) #2;
        end
    endtask
    task rows(input integer a, input integer b);            // until the panel is in rows a to b
        while (!(y >= a && y <= b)) @(posedge clk);
    endtask
    // a write of TRACE_PERSIST, and the model's
    task persist(input [1:0] v);
        begin
            write(`R_TRACE_PERSIST, {14'd0, v});
            if (v[1] || !m_on) m_clr = 1;
            m_on = v[0];
            if (y < 8'd240) dirty = 1;                      // the picture changes as it is drawn
            ra = `R_TRACE_PERSIST;
            repeat (3) @(posedge clk);
            if (rd !== {14'd0, m_clr, m_on}) bad("TRACE_PERSIST read");
            ra = 8'd0;
        end
    endtask
    integer base, f1, f2, spike;
    // a record: two triangles and a spike now and then, then one clock of rec_new
    task record;
        integer i, va, vb;
        begin
            f1 = 1 + $unsigned($random(seed)) % 7;
            f2 = 1 + $unsigned($random(seed)) % 7;
            base = $unsigned($random(seed)) % 60;
            spike = $unsigned($random(seed)) % 1000;
            for (i = 0; i < 1024; i = i + 1) begin
                va = ((i * f1 + base) % 80 < 40 ? (i * f1 + base) % 80 : 80 - (i * f1 + base) % 80) - 30 + base / 2;
                vb = ((i * f2 + base) % 60 < 30 ? (i * f2 + base) % 60 : 60 - (i * f2 + base) % 60) - 60 + base / 2;
                if (i >= spike && i < spike + 3) va = va + 50;
                @(posedge clk) #2 {we, waddr, wdata} = {1'b1, i[AW-1:0], vb[7:0], va[7:0]};
            end
            @(posedge clk) #2 {we, rec_new} = 2'b01;
            @(posedge clk) #2 rec_new = 0;
        end
    endtask
    task view(input live);                                  // applied by the write; D6, D7: the rows raised
        begin
            write(`R_TRACE_POS_A, $random(seed) % 20);
            write(`R_TRACE_POS_B, $random(seed) % 20);
            write(`R_TRACE_START0, $unsigned($random(seed)) % 4096);
            views = views + 1;
            write(`R_TRACE_INTERP, views % 2);              // it takes a point a column at most
            write(`R_TRACE_STEP, views % 2 ? 16'h00D0 : 16'h0300);
            write(`R_TRACE_CTRL, {8'd0, live, 4'd0, grid, 2'b11});
        end
    endtask
    reg live = 0;
    integer turns, part;                                    // all of them, or 40: a third is then enough to have seen
    initial begin
        turns = $test$plusargs("short") ? 40 : 90;          // under Icarus
        part = turns < 90 ? 3 : 1;
        for (k = 0; k < 300; k = k + 1) {m_a[k], m_b[k]} = {2{16'hFF00}};
        repeat (4) @(posedge clk);
        #2 rst = 0;
        write(`R_TRACE_STEP, 16'h0300);
        write(`R_TRACE_CTRL, 16'h0004);                     // the graticule alone
        @(posedge clk) go = 1;
        while (frames < 2) @(posedge clk);
        have_grat = 1;
        record;
        view(0);
        for (n = 0; n < turns; n = n + 1) begin
            rows(2, 30);
            // what a frame may meet, before row 200: a record or several, a view moved (with the clear it needs), a
            // clear, off and on, the graticule off, a read-back over a few rows or frames
            for (k = live ? 3 : 1; k > 0; k = k - 1) begin
                if (!live) rows(150, 230);                  // its pass is the next frame's
                record;
                repeat (4) @(posedge clk);
                while (live && trc.busy) @(posedge clk);
            end
            if (n % 8 == 5) live = !live;
            if (n % 8 == 5 || n % 11 == 7) begin            // as the firmware: the view, then the clear
                if (n % 22 == 7) grid = !grid;
                dirty = 1;
                view(live);
                persist({1'b1, n >= 24});                   // the first frames without it: the two levels alone
                if (live && n % 3 != 0) record;            // else the old picture stays, and the clear waits
            end else if (n % 13 == 4) persist({1'b1, n >= 24});
            else if (n % 17 == 9 && n > 24) begin
                persist(2'b00);
                if (n % 2) rows(240, 247);
                if (n % 4 == 3) rows(60, 120);
                persist(2'b01);
            end else if (n == 24) persist(2'b01);
            if (n % 10 == 6) begin
                rows(40, 235);
                #2 hold = 1;
                repeat ($unsigned($random(seed)) % 900000) @(posedge clk);
                rows(30, 200);
                #2 hold = 0;
            end
            if (n == 31 || n == 62) begin                   // the whole screen read back, after a frame with its band
                rows(232, 238);
                rows(100, 200);
                #2 hold = 1;
                for (k = 0; k < 76800; k = k + 1) begin
                    sx = k % 320;
                    sy = k / 320;
                    repeat (9) @(posedge clk);
                    #2 if (s_below !== want(k % 320, k / 320, m_on && !m_clr)) bad("a read-back pixel");
                    @(posedge clk);
                end
                rows(30, 200);
                #2 hold = 0;
            end
            if (n % 23 == 12 && n > 24) begin                         // a wipe cut short by the read-back
                persist(2'b11);
                rows(248, 255);
                while (!(y == 8'd0 && x > 9'd40 && x < 9'd300)) @(posedge clk);
                #2 hold = 1;
                rows(60, 100);
                #2 hold = 0;
            end
            rows(234, 238);
        end
        if (checked < 45 / part || banded < 100000 / part || dimmed < 1000 / part || wipes < 12 / part || cut < 3 / part) bad("too little seen");
        $display("%0d passes with the curve, %0d clocks the longest", curves, longest);
        if (lost != 0 || curves < 20 / part || longest >= 16384) bad("the curve's values lost, or its passes too long");
        if (errors == 0) $display("PASS persist (%0d frames, %0d compared, %0d pixels of the band, %0d dim without it, %0d clears, %0d cut short)",
                                  frames, checked, banded, dimmed, wipes, cut);
        $finish;
    end
endmodule
