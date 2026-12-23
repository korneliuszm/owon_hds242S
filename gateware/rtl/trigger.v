// Triggers on the undecimated samples (docs/gateware-registers.md "Triggers"). Two levels with hysteresis: crossings;
// a sequencer (trig_step.v) makes the kinds of them. fire comes 5 clocks after its sample; back 10 clocks after accept.
module trigger (
    input                   clk,
    input                   clear,      // forget what the signal did before
    input             [1:0] edge_sel,
    input                   src,        // the lane to watch, unless ilv
    input                   ilv,        // both lanes are one signal, a 4 ns before b
    input                   gen_src,    // watch gen_high instead, as a signal of 64 and -64
    input                   gen_high,
    input             [2:0] kind,
    input             [1:0] cond,
    input             [4:0] ac,         // 0: DC; else the AC coupling's shift, 1-24
    input signed      [7:0] level,
    input signed      [7:0] level2,
    input             [7:0] hyst,       // 0 counts as 1
    input            [31:0] t1,
    input            [31:0] t2,
    input            [31:0] hold,
    input            [15:0] count,
    input signed      [7:0] s_a,
    input signed      [7:0] s_b,
    output reg              fire,
    output reg              fire_b,     // with fire: the sample is lane b's
    input                   accept,
    output reg        [7:0] back,
    output                  busy
);
    // 1: the lanes
    reg signed [7:0] a1, b1, in;
    wire signed [8:0] sum = {s_a[7], s_a} + {s_b[7], s_b};
    wire unused_sum = sum[0];
    always @(posedge clk) begin
        a1 <= gen_src ? {!gen_high, 7'h40} : (src && !ilv) ? s_b : s_a;
        b1 <= gen_src ? {!gen_high, 7'h40} : s_b;
        in <= ilv ? sum[8:1] : src ? s_b : s_a;   // the filter's input, formed at a1's clock for timing
    end

    // 2: AC coupling, minus a running mean kept with 24 bits of fraction; its step uses the last clock's distance. From
    // a start the step is 1/2, and halves each time the samples since double, until it is 2^-AC
    reg signed [33:0] acc, d;
    reg        [24:0] age, pm1;                 // samples since the start; when age reaches pm1, the step halves
    reg        [4:0]  g, gc;                   // gc: g + 1, at most 24
    reg        [1:0]  she;                     // she_n's low bits, a clock on
    reg signed [7:0]  ya, yb;
    wire signed [33:0] in_hi = {{2{in[7]}}, in, 24'd0};
    wire signed [9:0] mean = acc[33:24];
    // d is kept shifted by she's top bits, from the value she takes with it: one shift is split over two clocks
    wire        [4:0] she_n = clear ? 5'd0 : gc > ac ? ac : gc;     // the step's shift, AC 25-31 as 24
    wire signed [33:0] d_n = in_hi - acc;
    function signed [7:0] clip(input signed [10:0] x);
        clip = x > 11'sd127 ? 8'sd127 : x < -11'sd128 ? -8'sd128 : x[7:0];
    endfunction
    always @(posedge clk) begin
        d   <= d_n >>> {she_n[4:2], 2'd0};
        acc <= acc + (d >>> she);
        she <= she_n[1:0];
        if (age != 25'h1FFFFFF) age <= age + 25'd1;
        if (age == pm1 && g != 5'd24) begin
            pm1 <= {pm1[23:0], 1'b1};
            g   <= g + 5'd1;
            gc  <= g == 5'd23 ? 5'd24 : g + 5'd2;
        end
        ya  <= ac == 5'd0 ? a1 : clip({{3{a1[7]}}, a1} - {mean[9], mean});
        yb  <= ac == 5'd0 ? b1 : clip({{3{b1[7]}}, b1} - {mean[9], mean});
        if (clear) begin
            acc <= in_hi;
            d   <= 34'sd0;
            age <= 25'd1;
            pm1 <= 25'd1;
            g   <= 5'd0;
            gc  <= 5'd1;
        end
    end

    // 3: comparisons with both levels; limits past the ADC's range can't be reached
    wire signed [9:0] gap = hyst == 8'd0 ? 10'sd1 : $signed({2'b00, hyst});
    wire signed [9:0] l1 = {{2{level[7]}}, level}, l2 = {{2{level2[7]}}, level2};
    reg signed  [9:0] lo1, hi1, lo2, hi2;
    reg signed  [7:0] ya3, yb3;
    reg [3:0] ca1, cb1, ca2, cb2;           // {>= level, <= level, at or below its low limit, at or above its high one}
    function [3:0] compare(input signed [7:0] y, input signed [9:0] l, input signed [9:0] lo, input signed [9:0] hi);
        reg signed [9:0] x;
        begin
            x = $signed({{2{y[7]}}, y});
            compare = {x >= l, x <= l, x <= lo, x >= hi};
        end
    endfunction
    always @(posedge clk) begin
        lo1 <= l1 - gap;
        hi1 <= l1 + gap;
        lo2 <= l2 - gap;
        hi2 <= l2 + gap;
        ya3 <= ya;
        yb3 <= yb;
        ca1 <= compare(ya, l1, lo1, hi1);
        cb1 <= compare(yb, l1, lo1, hi1);
        ca2 <= compare(ya, l2, lo2, hi2);
        cb2 <= compare(yb, l2, lo2, hi2);
    end

    // 4: crossings. up: was far enough below, so the next crossing upwards counts; dn the same downwards
    reg  up1, dn1, up2, dn2;
    function [5:0] order(input u, input r1, input f1, input r2, input f2);
        order = u ? {r1, f1, r2, f2, r1, f1} : {r1, f1, r1, f1, r2, f2};
    endfunction
    wire up1a = ca1[1] || (up1 && !ca1[3]), dn1a = ca1[0] || (dn1 && !ca1[2]);
    wire up2a = ca2[1] || (up2 && !ca2[3]), dn2a = ca2[0] || (dn2 && !ca2[2]);
    wire up1b = cb1[1] || (up1a && !cb1[3]), dn1b = cb1[0] || (dn1a && !cb1[2]);
    wire up2b = cb2[1] || (up2a && !cb2[3]), dn2b = cb2[0] || (dn2a && !cb2[2]);
    // {rise 1, fall 1, rise upper, fall upper, rise lower, fall lower} at sample a, b: registered in the sequencer
    wire       u2 = level2 > level;         // level 2 is the upper one
    wire [5:0] ea_n = order(u2, up1 && ca1[3], dn1 && ca1[2], up2 && ca2[3], dn2 && ca2[2]);     // but none at a clear
    wire [5:0] eb_n = !ilv ? 6'd0 : order(u2, up1a && cb1[3], dn1a && cb1[2], up2a && cb2[3], dn2a && cb2[2]);
    reg signed [7:0] ya4, yb4, p4;          // p4: the sample before ya4
    always @(posedge clk) begin
        up1 <= !clear && (ilv ? up1b : up1a);
        dn1 <= !clear && (ilv ? dn1b : dn1a);
        up2 <= !clear && (ilv ? up2b : up2a);
        dn2 <= !clear && (ilv ? dn2b : dn2a);
        ya4 <= ya3;
        yb4 <= yb3;
        p4  <= ilv ? yb4 : ya4;
    end

    // 5: the sequencer, sample a then sample b. el and elh count samples from the mark and the hold's mark to sample a;
    // what they reach is found a clock ahead, so only the steps lie between one clock's flags and the next's
    localparam [31:0] FAR = 32'hFFFF_FFFF;
    reg  [31:0] elr, elhr;                          // as el and elh, before last clock's marks
    reg         ma_r, mb_r, fa_r, fb_r;             // last clock's marks and hold marks, at sample a and b
    reg  [31:0] t1i, t1j, t2i, t2j, hi_, hj_;        // T - inc and T - 1 - inc, at least 0
    reg  [2:0]  le1, le2, leh;                      // T at most 1, 2, 3
    reg  [2:0]  ga, gb;                             // {T1, T2, HOLD} reached at sample a, at sample b
    reg  [4:0]  st;
    reg  [15:0] c, nm1, nm2;
    reg  [1:0]  inc;
    reg         z1, z2, upper2, n1, n2;
    reg  [15:0] cn;                                 // N, 0 counting as 1
    reg  [2:0]  f, f_one, f_two, f_top, f_clr;      // c == {cn, nm1, nm2}, now; for c 1, 2, FFFF, at a clear
    reg  [15:0] p1n, p1a, p1b, p2n, p2a, p2b;       // cn, nm1, nm2 less 1 and 2: c + 1 or 2 equals them
    initial begin                                   // every register starts at 0, as TD would not otherwise
        a1 = 0;
        b1 = 0;
        in = 0;
        acc = 0;
        d = 0;
        age = 0;
        pm1 = 0;
        g = 0;
        gc = 1;
        she = 0;
        ya = 0;
        yb = 0;
        lo1 = 0;
        hi1 = 0;
        lo2 = 0;
        hi2 = 0;
        ya3 = 0;
        yb3 = 0;
        ca1 = 0;
        cb1 = 0;
        ca2 = 0;
        cb2 = 0;
        up1 = 0;
        dn1 = 0;
        up2 = 0;
        dn2 = 0;
        ya4 = 0;
        yb4 = 0;
        p4 = 0;
        t1i = 0;
        t1j = 0;
        t2i = 0;
        t2j = 0;
        hi_ = 0;
        hj_ = 0;
        le1 = 0;
        le2 = 0;
        leh = 0;
        nm1 = 0;
        nm2 = 0;
        inc = 0;
        z1 = 0;
        z2 = 0;
        upper2 = 0;
        n1 = 0;
        n2 = 0;
        cn = 0;
        {f, f_one, f_two, f_top, f_clr} = 15'd0;
        {p1n, p1a, p1b, p2n, p2a, p2b} = 96'd0;
    end
    wire [4:0]  st_a, st_b;
    wire        cand_a, cand_b, mk_a, mk_b, edge_a, idle_a, edge_b, idle_b;
    wire        t1_0 = t1 == 32'd0, t1_1 = t1 <= 32'd1;
    wire [1:0]  lev_a, lev_b;
    function [31:0] less(input [31:0] t, input [2:0] k);
        less = t > {29'd0, k} ? t - {29'd0, k} : 32'd0;
    endfunction
    initial begin
        elr = FAR;
        elhr = FAR;
        {ma_r, mb_r, fa_r, fb_r} = 4'd0;
        ga = 3'h7;
        gb = 3'h7;
        st = 5'd0;
        c = 16'd0;
    end
    always @(posedge clk) begin
        inc <= ilv ? 2'd2 : 2'd1;
        t1i <= less(t1, {1'b0, inc});
        t1j <= less(t1, {1'b0, inc} + 3'd1);
        t2i <= less(t2, {1'b0, inc});
        t2j <= less(t2, {1'b0, inc} + 3'd1);
        hi_ <= less(hold, {1'b0, inc});
        hj_ <= less(hold, {1'b0, inc} + 3'd1);
        le1 <= {t1 <= 32'd3, t1 <= 32'd2, t1_1};
        le2 <= {t2 <= 32'd3, t2 <= 32'd2, t2 <= 32'd1};
        leh <= {hold <= 32'd3, hold <= 32'd2, hold <= 32'd1};
        {z1, z2} <= {t1_0, t2 == 32'd0};
        upper2 <= level2 > level;
        n1  <= count <= 16'd1;
        cn  <= count == 16'd0 ? 16'd1 : count;
        n2  <= count == 16'd2;
        nm1 <= count - 16'd1;
        nm2 <= count - 16'd2;
        {p1n, p1a, p1b, p2n, p2a, p2b} <= {cn - 16'd1, nm1 - 16'd1, nm2 - 16'd1, cn - 16'd2, nm1 - 16'd2, nm2 - 16'd2};
        f_one <= {cn == 16'd1, nm1 == 16'd1, nm2 == 16'd1};
        f_two <= {cn == 16'd2, nm1 == 16'd2, nm2 == 16'd2};
        f_top <= {cn == 16'hFFFF, nm1 == 16'hFFFF, nm2 == 16'hFFFF};
        f_clr <= z1 ? {1'b1, cn == nm1, cn == nm2} : f_top;
    end
    trig_step seq (.clk(clk), .clear(clear), .ea_n(ea_n), .eb_n(eb_n), .rok_n(edge_sel != 2'd1),
                   .fok_n(edge_sel != 2'd0), .z1_n(t1_0), .o1_n(t1_1), .kind(kind), .cond(cond), .ga(ga[2:1]),
                   .gb(gb[2:1]), .f(f), .n1(n1), .n2(n2), .z1(z1), .z2(z2), .o1(le1[0]), .o2(le2[0]), .st(st),
                   .st_a(st_a), .st_b(st_b), .cand_a(cand_a), .cand_b(cand_b), .mk_a(mk_a), .mk_b(mk_b),
                   .edge_a(edge_a), .idle_a(idle_a), .edge_b(edge_b), .idle_b(idle_b), .lev_a(lev_a), .lev_b(lev_b));
    wire        use_b = ilv;
    wire        mb = use_b && mk_b;
    wire [31:0] el  = mb_r ? 32'd1 : ma_r ? {30'd0, inc} : elr;
    wire [31:0] elh = fb_r ? 32'd1 : fa_r ? {30'd0, inc} : elhr;
    wire [31:0] el_up = el + {30'd0, inc}, elh_up = elh + {30'd0, inc};
    // their carries out, without the adder's chain: only elr and elhr can be near FAR (timing, 2026-12-18)
    wire        el_sat = !mb_r && !ma_r && &elr[31:2] && {1'b0, elr[1:0]} + {1'b0, inc} > 3'd3;
    wire        elh_sat = !fb_r && !fa_r && &elhr[31:2] && {1'b0, elhr[1:0]} + {1'b0, inc} > 3'd3;
    wire [16:0] c1 = {1'b0, c} + 17'd1, c2 = {1'b0, c} + 17'd2;
    wire [15:0] c1s = c1[16] ? 16'hFFFF : c1[15:0], c2s = c2[16] ? 16'hFFFF : c2[15:0];
    wire [2:0]  f1s = c1[16] ? f_top : {c == p1n, c == p1a, c == p1b};    // f for c1s, c2s
    wire [2:0]  f2s = c2[16] ? f_top : {c == p2n, c == p2a, c == p2b};
    // {at sample a, at sample b}: after a mark at sample b the count is 1 at the next sample a, after one at a, inc
    wire [1:0]  at_one_1 = {le1[0], le1[1]}, at_inc_1 = inc == 2'd2 ? {le1[1], le1[2]} : {le1[0], le1[1]};
    wire [1:0]  at_one_2 = {le2[0], le2[1]}, at_inc_2 = inc == 2'd2 ? {le2[1], le2[2]} : {le2[0], le2[1]};
    wire [1:0]  at_one_h = {leh[0], leh[1]}, at_inc_h = inc == 2'd2 ? {leh[1], leh[2]} : {leh[0], leh[1]};
    // holdoff, last: fire_a and hb (hold marks), and the hold's reached bits picked by the candidates (timing)
    wire        fire_a = cand_a && ga[0], hb = use_b && cand_b && (fire_a ? leh[0] : gb[0]);
    wire [1:0]  h00 = {elh >= hi_, elh >= hj_}, h01 = use_b && gb[0] ? at_one_h : h00;
    wire [1:0]  h10 = ga[0] ? at_inc_h : h00, h11 = ga[0] ? (use_b && leh[0] ? at_one_h : at_inc_h) : h01;

    reg signed [7:0] prev, cur;
    reg        [1:0] lv;                     // the level that fired; at, the level, follows it combinationally
    wire signed [7:0] at = lv == 2'd0 ? level : lv == 2'd1 ? (upper2 ? level2 : level) :
                           lv == 2'd2 ? (upper2 ? level : level2) : 8'sd0;
    reg              frac;
    always @(posedge clk) begin
        st  <= use_b ? st_b : st_a;
        elr  <= el_sat ? FAR : el_up;
        elhr <= elh_sat ? FAR : elh_up;
        {ma_r, mb_r, fa_r, fb_r} <= {mk_a, mb, fire_a, hb};
        {ga[2], gb[2]} <= mb ? at_one_1 : mk_a ? at_inc_1 : {el >= t1i, el >= t1j};
        {ga[1], gb[1]} <= mb ? at_one_2 : mk_a ? at_inc_2 : {el >= t2i, el >= t2j};
        {ga[0], gb[0]} <= cand_b ? (cand_a ? h11 : h01) : cand_a ? h10 : h00;
        c <= use_b && edge_b && idle_b ? 16'd1 : edge_a && idle_a ? (use_b && edge_b ? 16'd2 : 16'd1) :
             edge_a && use_b && edge_b ? c2s : edge_a || (use_b && edge_b) ? c1s : c;
        f <= use_b && edge_b && idle_b ? f_one : edge_a && idle_a ? (use_b && edge_b ? f_two : f_one) :
             edge_a && use_b && edge_b ? f2s : edge_a || (use_b && edge_b) ? f1s : f;
        fire   <= !clear && (fire_a || (use_b && cand_b && gb[0]));
        fire_b <= !fire_a;
        prev   <= fire_a ? p4 : ya4;
        cur    <= fire_a ? ya4 : yb4;
        lv     <= fire_a ? lev_a : lev_b;
        frac <= (fire_a ? lev_a : lev_b) != 2'd3;
        if (clear) begin            // as if a crossing had just been seen: the Nth edge's T1 counts from the start
            st  <= 5'd1;
            c   <= z1 ? cn : 16'hFFFF;
            f   <= f_clr;
            elr  <= FAR;
            elhr <= FAR;
            {ma_r, mb_r, fa_r, fb_r} <= 4'b0100;
            {ga[2], gb[2]} <= at_one_1;
            {ga[1], gb[1]} <= at_one_2;
            {ga[0], gb[0]} <= 2'b11;
        end
    end

    // back = 256 x (cur - at) / (cur - prev), by long division; the first is always the smaller
    reg  [3:0] bits;
    reg  [7:0] num;
    initial {back, bits} = 12'd0;              // FRAC reads 0 before the first start
    reg  [8:0] den;
    wire       down = cur < prev;
    wire [8:0] over = down ? {at[7], at} - {cur[7], cur} : {cur[7], cur} - {at[7], at};
    wire [8:0] step = down ? {prev[7], prev} - {cur[7], cur} : {cur[7], cur} - {prev[7], prev};
    wire [9:0] dif = {1'b0, num, 1'b0} - {1'b0, den};     // one subtraction: its borrow is the bit (timing)
    wire       one = !dif[9];
    wire [7:0] rest = one ? dif[7:0] : {num[6:0], 1'b0};
    reg  [7:0] over1;
    reg  [8:0] step1;
    reg        begins, real1;
    initial begin
        fire = 0;
        fire_b = 0;
        prev = 0;
        cur = 0;
        lv = 0;
        frac = 0;
        num = 0;
        den = 0;
        over1 = 0;
        step1 = 0;
        begins = 0;
        real1 = 0;
    end
    assign busy = begins || bits != 4'd0;
    always @(posedge clk) begin
        over1  <= over[7:0];
        step1  <= step;
        real1  <= fire && frac;
        begins <= accept && !clear;
        if (begins) begin
            num  <= over1;
            den  <= step1;
            bits <= real1 ? 4'd8 : 4'd0;
            back <= 8'd0;
        end else if (bits != 4'd0) begin
            bits <= bits - 4'd1;
            num  <= rest;
            back <= {back[6:0], one};
        end
        if (clear) begin
            bits <= 4'd0;
            back <= 8'd0;
        end
    end
    wire unused = &{1'b0, over[8], dif[8], unused_sum};
endmodule
