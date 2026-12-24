// The trigger's sequencer for one clock's two samples, a then b: crossings of both levels in, each kind's state and a
// candidate out, before holdoff. Crossings in one sample go upwards from the lower level, downwards from the upper one.
module trig_step (
    input             clk,
    input             clear,        // next clock's crossings are none
    input      [5:0]  ea_n, eb_n,   // else these: {rise 1, fall 1, rise upper, fall upper, rise lower, fall lower}
    input             rok_n, fok_n, // next clock's: rising (falling) crossings count (EDGE 0, 2, 3; 1, 2, 3)
    input             z1_n, o1_n,   // next clock's z1, o1
    input      [2:0]  kind,
    input      [1:0]  cond,
    input      [2:1]  ga, gb,       // {T1, T2} reached from a mark before this clock, at sample a, at b
    input      [2:0]  f,            // the count equals {N, N - 1, N - 2}
    input             n1, n2,       // N is 1, N is 2
    input             z1, z2, o1, o2,   // T1 or T2 is 0; T1, T2 at most 1
    input      [4:0]  st,           // {valid, mark is a rise, runt above, runt below, an edge seen}
    output reg [4:0]  st_a, st_b,   // after sample a, after both
    output reg        cand_a, cand_b,
    output reg        mk_a, mk_b,   // a mark in sample a, in b
    output reg        edge_a, idle_a, edge_b, idle_b,   // Nth edge: a crossing, and whether it starts a new count
    output reg [1:0]  lev_a, lev_b  // where it crossed: 0 level 1, 1 the upper level, 2 the lower, 3 nowhere (timeout)
);
    localparam EDGE = 3'd0, PULSE = 3'd1, RUNT = 3'd2, WINDOW = 3'd3, SLOPE = 3'd4, TIMEOUT = 3'd5, NTH = 3'd6;
    // What needs only the crossings (and EDGE and T1, registered a clock late anyway) is decoded a clock ahead, for
    // both samples and each value of the state bits they meet (timing, 2026-12-18): this clock picks by state and kind
    localparam W = 76;
    function [W-1:0] pre(input [5:0] ea, input [5:0] eb, input rok, input fok, input tz, input to);
        reg r1a, f1a, rha, fha, rla, fla, r1b, f1b, rhb, fhb, rlb, flb, ex, ey, bx, by, mx, my;
        reg ran, rap, ra0, pap, pa0, na0, rbn, rbp, rb0, pbp, pb0, nb0, sva0, svav, sua0, suau, svb0, svbv, sub0, subu;
        reg mkx, cf, cr, va, ua;
        reg [2:0] zx, ax, zy, yy, xy;
        reg [5:0] lx, ly;
        integer s;
        begin
            {r1a, f1a, rha, fha, rla, fla} = ea;
            {r1b, f1b, rhb, fhb, rlb, flb} = eb;
            ex = (rok && r1a) || (fok && f1a);      // a crossing that counts, one that doesn't, either
            ey = (rok && r1b) || (fok && f1b);
            bx = (!fok && f1a) || (!rok && r1a);
            by = (!fok && f1b) || (!rok && r1b);
            mx = r1a || f1a;
            my = r1b || f1b;
            // runt: cand = r0 | rn & n | rp & p, p' = p0 | pp & p, n' = n0 | pp & n
            ran = rha && fok;
            rap = fla && rok && !rha;
            ra0 = rap && rla;
            pap = !fla && !rha;
            pa0 = pap && rla;
            na0 = !fla && fha;
            rbn = rhb && fok;
            rbp = flb && rok && !rhb;
            rb0 = rbp && rlb;
            pbp = !flb && !rhb;
            pb0 = pbp && rlb;
            nb0 = !flb && fhb;
            // slope: v' = v0 | vv & v, up' = u0 | uu & up; candidates [v 0, v & !up, v & up]: wz (from a mark in the
            // sample), else wa (y: w1 after a mark at a, else wb)
            sva0 = !fla && (fha || (!rha && rla));
            svav = !fla && !rha;
            sua0 = !fha && rla;
            suau = !fha;
            svb0 = !flb && (fhb || (!rhb && rlb));
            svbv = !flb && !rhb;
            sub0 = !fhb && rlb;
            subu = !fhb;
            mkx = rla || fha;
            for (s = 0; s < 3; s = s + 1) begin
                cf = fla && fok && (fha || (!rha && !rla && s == 1));
                cr = rha && rok && (rla || s == 2);
                zx[s] = cf ? fha : cr && rla;
                ax[s] = cf ? !fha : cr && !rla;
                lx[2*s +: 2] = cf ? 2'd2 : cr ? 2'd1 : 2'd0;
                va = sva0 || (svav && s != 0);
                ua = sua0 || (suau && s == 2);      // with v 0 the candidate doesn't depend on up
                cf = flb && fok && (fhb || (!rhb && !rlb && va && !ua));
                cr = rhb && rok && (rlb || (va && ua));
                zy[s] = cf ? fhb : cr && rlb;
                yy[s] = (cf ? !fhb : cr && !rlb) && mkx;
                xy[s] = (cf ? !fhb : cr && !rlb) && !mkx;
                ly[2*s +: 2] = cf ? 2'd2 : cr ? 2'd1 : 2'd0;
            end
            pre = {ex, ey, mx, my, r1a, mx && (r1a ? f1b && rok : r1b && fok), !mx && f1b && rok, !mx && r1b && fok,
                   mx || my, my ? r1b : r1a, f1a && rok, r1a && fok,
                   ra0, ran, rap, pa0, pap, na0, rb0 || (rbn && na0) || (rbp && pa0), rbn && na0, rbp && pap,
                   rbn && pap, pb0 || (pbp && pa0), pbp && pap, nb0 || (pbp && na0), pbp && pap, rb0 || (rbp && pa0),
                   (rla && rok) || (rha && fok) || (fha && rok) || (fla && fok),
                   fha && rok ? 2'd1 : fla && fok ? 2'd2 : rla && rok ? 2'd2 : rha && fok ? 2'd1 : 2'd0,
                   (rlb && rok) || (rhb && fok) || (fhb && rok) || (flb && fok),
                   fhb && rok ? 2'd1 : flb && fok ? 2'd2 : rlb && rok ? 2'd2 : rhb && fok ? 2'd1 : 2'd0,
                   sva0, svav, sua0, suau, svb0 || (svbv && sva0), svbv && svav, sub0 || (subu && sua0), subu && suau,
                   mkx, rlb || fhb, zx, ax, lx, zy, yy, xy, ly,
                   ex && tz, !ex && !bx, ex && !tz, (ey && tz) || (!ey && !by && ex && !tz && to),
                   !ey && !by && !ex && !bx, (ey && !tz) || (!ey && !by && ex && !tz && !to)};
        end
    endfunction
    reg [W-1:0] pv;
    initial pv = {W{1'b0}};
    wire [W-1:0] pv0 = pre(6'd0, 6'd0, 1'b0, 1'b0, 1'b0, 1'b0);      // no crossings: the rest doesn't matter
    // clear last (timing). A wire, so a simulator works it out only when a crossing changes: called in the clocked
    // block, it made Icarus run the trigger 1.5 x slower
    wire [W-1:0] pv_n = clear ? pv0 : pre(ea_n, eb_n, rok_n, fok_n, z1_n, o1_n);
    always @(posedge clk) pv <= pv_n;
    wire ex, ey, mx, my, r1a, k1, k0u, k0d, mxy, uxy, pxu, pxd;     // edge, pulse
    wire ra0, ran, rap, pa0, pap, na0, c0, l10, cbp, cbn, sp0, spp, sn0, snn, l20;     // runt
    wire wcx, wcy;                                                  // window
    wire [1:0] wlx, wly;
    wire sva0, svav, sua0, suau, svv0, svvv, suu0, suuu, mkx, mky;  // slope
    wire [2:0] zx, ax, zy, yy, xy;
    wire [5:0] lx, ly;
    wire ta0, tav, tv0, tb0, tbv, tw0;                              // timeout
    assign {ex, ey, mx, my, r1a, k1, k0u, k0d, mxy, uxy, pxu, pxd, ra0, ran, rap, pa0, pap, na0, c0, l10, cbp, cbn,
            sp0, spp, sn0, snn, l20, wcx, wlx, wcy, wly, sva0, svav, sua0, suau, svv0, svvv, suu0, suuu, mkx, mky,
            zx, ax, lx, zy, yy, xy, ly, ta0, tav, tv0, tb0, tbv, tw0} = pv;

    function width_ok(input [1:0] how, input t1_reached, input t2_reached);
        case (how)
            2'd0: width_ok = !t1_reached;
            2'd1: width_ok = t1_reached;
            2'd2: width_ok = t1_reached && !t2_reached;
            default: width_ok = !t1_reached || t2_reached;
        endcase
    endfunction
    wire wa = width_ok(cond, ga[2], ga[1]), wb = width_ok(cond, gb[2], gb[1]);    // from a mark before the sample
    wire w1 = width_ok(cond, o1, o2), wz = width_ok(cond, z1, z2);                // in the sample before, in this one
    wire v = st[4], up = st[3], p = st[2], n = st[1], sn = st[0];
    function [2:0] pick(input sv, input su, input [8:0] t);      // slope's tables by v and up
        pick = !sv ? t[2:0] : su ? t[8:6] : t[5:3];
    endfunction
    wire [2:0] sx = pick(v, up, {ax[2], zx[2], 1'b0, ax[1], zx[1], 1'b0, ax[0], zx[0], 1'b0});
    wire [2:0] sy = pick(v, up, {xy[2], yy[2], zy[2], xy[1], yy[1], zy[1], xy[0], yy[0], zy[0]});
    wire [2:0] slx = pick(v, up, {1'b0, lx[5:4], 1'b0, lx[3:2], 1'b0, lx[1:0]});
    wire [2:0] sly = pick(v, up, {1'b0, ly[5:4], 1'b0, ly[3:2], 1'b0, ly[1:0]});
    // Nth edge: whether sample a starts a new count; sample b's after a crossing at a (1) or none (0)
    wire idx = !sn || (!z1 && ga[2]) || (z1 && f[2]);
    wire eqx = f[1] && !n1;
    wire idy0 = !sn || (!z1 && gb[2]) || (z1 && f[2]);
    wire atn1 = idx ? n1 : eqx, eqy1 = idx ? n2 : f[0] && !n1 && !n2;
    wire idy1 = (!z1 && o1) || (z1 && atn1);
    wire unused = &{1'b0, sx[0], slx[2], sly[2]};
    always @* begin
        st_a = st;
        st_b = st;
        {cand_a, cand_b, mk_a, mk_b, edge_a, idle_a, edge_b, idle_b} = 8'd0;
        {lev_a, lev_b} = 4'd0;
        case (kind)
            EDGE: {cand_a, cand_b} = {ex, ey};
            PULSE: begin
                cand_a = v && (up ? pxu : pxd) && wa;
                cand_b = (k1 && w1) || (v && (up ? k0u : k0d) && wb);
                {mk_a, mk_b} = {mx, my};
                st_a[4:3] = {mx || v, mx ? r1a : up};
                st_b[4:3] = {mxy || v, mxy ? uxy : up};
            end
            RUNT: begin
                cand_a = ra0 || (ran && n) || (rap && p);
                lev_a = ra0 || (rap && p) ? 2'd2 : ran && n ? 2'd1 : 2'd0;
                cand_b = c0 || (cbn && n) || (cbp && p);
                lev_b = l20 || (cbp && p) ? 2'd2 : l10 || (cbn && n) ? 2'd1 : 2'd0;
                st_a[2:1] = {pa0 || (pap && p), na0 || (pap && n)};
                st_b[2:1] = {sp0 || (spp && p), sn0 || (snn && n)};
            end
            WINDOW: {cand_a, lev_a, cand_b, lev_b} = {wcx, wlx, wcy, wly};
            SLOPE: begin
                cand_a = (sx[1] && wz) || (sx[2] && wa);
                cand_b = (sy[0] && wz) || (sy[1] && w1) || (sy[2] && wb);
                {lev_a, lev_b} = {slx[1:0], sly[1:0]};
                {mk_a, mk_b} = {mkx, mky};
                st_a[4:3] = {sva0 || (svav && v), sua0 || (suau && up)};
                st_b[4:3] = {svv0 || (svvv && v), suu0 || (suuu && up)};
            end
            TIMEOUT: begin
                cand_a = ta0 || (tav && v && ga[2]);
                cand_b = tb0 || (tbv && v && !ga[2] && gb[2]);
                {lev_a, lev_b} = {{2{cand_a}}, {2{cand_b}}};
                {mk_a, mk_b} = {ex, ey};
                st_a[4] = tv0 || (tav && v && !ga[2]);
                st_b[4] = tw0 || (tbv && v && !ga[2] && !gb[2]);
            end
            NTH: begin
                cand_a = ex && (idx ? n1 : eqx);
                cand_b = ey && (ex ? (idy1 ? n1 : eqy1) : (idy0 ? n1 : eqx));
                {mk_a, mk_b, edge_a, edge_b} = {ex, ey, ex, ey};
                {idle_a, idle_b} = {ex && idx, ey && (ex ? idy1 : idy0)};
                st_a[0] = sn || ex;
                st_b[0] = sn || ex || ey;
            end
            default: ;
        endcase
    end
endmodule
