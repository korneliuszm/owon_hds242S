// What lies below the MCU's frame, at the panel's position and at the screen read-back's (shot.v): the column store,
// the two reference slots and a trace_pixel for each. The panel's colour is ready 5 clocks after x, y move; the read-back's within 9.
module trace_layer (
    input             clk,
    input             rst,
    input      [8:0]  x,                // the panel's pixel, held at least 6 clocks
    input      [7:0]  y,
    input      [8:0]  sx,               // the read-back's
    input      [7:0]  sy,
    input      [1:0]  show,             // CH1, CH2
    input             grid,
    input      [15:0] c_ch1,            // stock's colours: C2, C3, CD for dots and axes, C7 for border and ticks
    input      [15:0] c_ch2,
    input      [15:0] c_dot,
    input      [15:0] c_edge,
    // the column store: written by trace_cols into the bank not shown, three clocks later; merge: joined with its rows
    input             merge,
    input             we,
    input      [8:0]  wa,
    input      [15:0] wd_a,
    input      [15:0] wd_b,
    input             swap,             // show the bank written: at the earliest three clocks after the last we, and in the
                                        // blanking: the panel's copy of the hidden bank is of the column written
    output     [15:0] below,
    output     [15:0] s_below,
    // the reference slots: {top row, bottom row} a column, written by the MCU (REF_DATA), one bank
    input      [1:0]  r_show,
    input      [15:0] c_ref,
    input             r_we,
    input      [9:0]  r_wa,             // the slot, the column
    input      [15:0] r_wd,
    // the highest and lowest row each column has reached: joined with the picture as the panel reads its columns
    input             p_join,
    input             p_wipe,           // the picture alone in their place
    input             p_show,
    // the rows of the last capture of the picture alone, drawn bright with the joined ones dim behind; CH2's in points.v
    input             last,             // the pass writing is that capture's
    input             l_ok,             // they are the shown picture's; else the joined rows are bright
    output     [8:0]  l_col,
    input      [15:0] l_q
);
    // Each channel's two banks, {top row, bottom row} a column: 512 x 16 each, one ERAM9K (as one 1024 x 32, TD wanted
    // an ERAM32K). One read port each: the shown bank's takes the panel's column in the clock after its position moves,
    // the read-back's in the others; the hidden bank's the column being written, for the merge.
    reg  [15:0] a0 [0:511], a1 [0:511], b0 [0:511], b1 [0:511];
    reg  [15:0] ra0, ra1, rb0, rb1, ha, hb, sa, sb;    // read; the shown bank's, held for the panel, the shot
    reg  [15:0] r0 [0:511], r1 [0:511];  // the reference slots: one ERAM9K each
    reg  [15:0] rr0, rr1, hr0, hr1, sr0, sr1;
    reg  [15:0] pa [0:511], pb [0:511];  // the rows reached, CH1's and CH2's: one ERAM9K each, read as the slots are
    reg  [15:0] rpa, rpb, hpa, hpb, spa, spb;
    reg  [15:0] la [0:511];             // CH1's rows of the last capture: one ERAM9K, written in the blanking
    reg  [15:0] rla, hla, hlb, sla, slb;
    reg         m_last;
    reg         j0, j1, j2;             // the join: the picture's rows taken, joined, written, 5 clocks from the move
    reg  [8:0]  pcol;
    reg  [15:0] qja, qjb, wja, wjb;
    reg         front, front2;          // the bank shown; as the reads were made
    reg         m_we, n_we, b_we;       // the write waiting for its old rows, with them, and joined
    reg  [8:0]  m_wa, n_wa, b_wa;
    reg  [15:0] m_a, m_b, n_a, n_b, o_a, o_b, b_a, b_b;
    reg  [8:0]  lx;
    reg  [7:0]  ly;
    reg         pnew, was;              // the panel's turn now; the read just made was its
    wire [8:0]  col, s_col;
    reg  [8:0]  sx1;                    // the read-back's position a clock on: its nine leave time, its route here none
    reg  [7:0]  sy1;
    wire [8:0]  rad = pnew ? col : s_col;
    assign      l_col = rad;
    wire [8:0]  rad0 = front ? wa : rad, rad1 = front ? rad : wa;
    wire [15:0] now_a = front2 ? ra1 : ra0, now_b = front2 ? rb1 : rb0;
    function [15:0] both(input [15:0] p, input [15:0] q);      // the higher top, the lower bottom; FF00, none, loses
        both = {p[15:8] <= q[15:8] ? p[15:8] : q[15:8], p[7:0] >= q[7:0] ? p[7:0] : q[7:0]};
    endfunction
    integer     i;
    initial begin
        for (i = 0; i < 512; i = i + 1) {a0[i], a1[i], b0[i], b1[i], r0[i], r1[i], pa[i], pb[i], la[i]} = {9{16'hFF00}};
        {front, front2, lx, ly, pnew, was, sx1, sy1} = {2'b0, 17'd0, 2'b0, 17'd0};
        {ra0, ra1, rb0, rb1, ha, hb, sa, sb} = {8{16'd0}};
        {rr0, rr1, hr0, hr1, sr0, sr1} = {6{16'd0}};
        {rpa, rpb, hpa, hpb, spa, spb, qja, qjb, wja, wjb} = {10{16'd0}};
        {j0, j1, j2, pcol} = 12'd0;
        {rla, hla, hlb, sla, slb, m_last} = 81'd0;
        {m_we, n_we, b_we, m_wa, n_wa, b_wa} = 30'd0;
        {m_a, m_b, n_a, n_b, o_a, o_b, b_a, b_b} = 128'd0;
    end
    always @(posedge clk) begin
        {m_we, m_wa, m_a, m_b, m_last} <= {we, wa, wd_a, wd_b, last};
        if (m_we && m_last) la[m_wa] <= m_a;
        {n_we, n_wa, n_a, n_b} <= {m_we, m_wa, m_a, m_b};
        {o_a, o_b} <= front ? {ra0, rb0} : {ra1, rb1};             // a clock of their own: the memory's output is slow
        {b_we, b_wa} <= {n_we, n_wa};
        {b_a, b_b} <= merge ? {both(n_a, o_a), both(n_b, o_b)} : {n_a, n_b};
        if (b_we && front) {a0[b_wa], b0[b_wa]} <= {b_a, b_b};     // into the bank not shown
        if (b_we && !front) {a1[b_wa], b1[b_wa]} <= {b_a, b_b};
        if (r_we && !r_wa[9]) r0[r_wa[8:0]] <= r_wd;
        if (r_we && r_wa[9]) r1[r_wa[8:0]] <= r_wd;
        {lx, ly} <= {x, y};
        {sx1, sy1} <= {sx, sy};
        pnew <= x != lx || y != ly;
        {ra0, ra1, rb0, rb1, rr0, rr1} <= {a0[rad0], a1[rad1], b0[rad0], b1[rad1], r0[rad], r1[rad]};
        {rpa, rpb, rla} <= {pa[rad], pb[rad], la[rad]};
        was <= pnew;
        // of the bank shown as these were read, so a swap meanwhile shows and joins no other column's rows
        if (was) {ha, hb, hr0, hr1, hpa, hpb, hla, hlb} <= {now_a, now_b, rr0, rr1, rpa, rpb, rla, l_q};
        else {sa, sb, sr0, sr1, spa, spb, sla, slb} <= {now_a, now_b, rr0, rr1, rpa, rpb, rla, l_q};
        if (pnew) pcol <= col;
        {j0, j1, j2} <= {was && p_join, j0, j1};
        {qja, qjb} <= {ha, hb};
        {wja, wjb} <= p_wipe ? {qja, qjb} : {both(qja, hpa), both(qjb, hpb)};
        if (j2) {pa[pcol], pb[pcol]} <= {wja, wjb};
        front2 <= front;
        if (swap) front <= !front;
        if (rst) {front, m_we, n_we, b_we, j0, j1, j2} <= 7'd0;
    end
    // the panel's spans from the held copy, a clock after the read: off the memory's output path
    trace_pixel panel (.clk(clk), .x(x), .y(y), .col(col), .qa(ha), .qb(hb),
                       .show(show), .grid(grid), .c_ch1(c_ch1), .c_ch2(c_ch2), .c_dot(c_dot), .c_edge(c_edge),
                       .qr0(hr0), .qr1(hr1), .r_show(r_show), .c_ref(c_ref), .qpa(hpa), .qpb(hpb), .p_show(p_show),
                       .qla(hla), .qlb(hlb), .l_ok(l_ok),
                       .below(below));
    trace_pixel shot (.clk(clk), .x(sx1), .y(sy1), .col(s_col), .qa(sa), .qb(sb),
                      .show(show), .grid(grid), .c_ch1(c_ch1), .c_ch2(c_ch2), .c_dot(c_dot), .c_edge(c_edge),
                      .qr0(sr0), .qr1(sr1), .r_show(r_show), .c_ref(c_ref), .qpa(spa), .qpb(spb), .p_show(p_show),
                      .qla(sla), .qlb(slb), .l_ok(l_ok),
                      .below(s_below));
endmodule
