// One channel's measurements over a trace pass's points in view, published when the pass is shown, and the levels its
// next pass uses, from the last published set with points (docs/gateware-registers.md "Measurements"). Sums are as wide
// as they can get: a pass has under 300 x 256 = 76,800 points in view, and the widths and times it sums never overlap.
module meas_chan (
    input                    clk,
    input                    rst,
    input                    clr,       // a pass begins; in step with the points, never with one
    input                    v,         // a point of this channel
    input      signed [15:0] lo,
    input      signed [15:0] hi,
    input             [15:0] idx,       // its place among the points in view
    input              [8:0] unit,      // a count in the pass's points: the hysteresis's least
    input                    over,      // the pass is over, at least 4 clocks after its last point
    input                    with_prev, // it joins those before in a picture: so do its extremes
    input                    pub,       // the pass is shown: at least 5 clocks after its last point, 1 after over
    input                    c_we,      // the set goes to LUT memory in the seven clocks from pub on, four words in each
    input              [3:0] c_at,      // {bank, row}
    input              [3:0] r_at,      // {bank, row} to read
    output            [63:0] r_set      // its words, the first in bits 15:0
);
    localparam signed [15:0] MAX16 = 16'sh7FFF, MIN16 = -16'sh8000;
    localparam [1:0] UNK = 2'd0, LOW = 2'd1, HIGH = 2'd2;

    // Levels: from the last published MAX and MIN with points, five clocks on
    reg  signed [15:0] lv_max, lv_min, mid, p10, p90;
    reg         [8:0]  lv_unit;         // that set's
    reg  signed [17:0] upper, lower;
    reg         [16:0] dif;
    reg         [12:0] q, hy;
    reg         [24:0] dqa;             // x 205 in adders over three clocks (a multiplier each, else): 192; 5, 13
    reg         [20:0] dq5, dqb;
    wire        [24:0] dq = {dqa[24:6] + {4'd0, dqb[20:6]}, dqb[5:0]};  // 192's low six bits are 0
    wire        [16:0] lv_sum = {lv_max[15], lv_max} + {lv_min[15], lv_min};
    // S1: compared, squared, summed
    reg                v1, c1, up1, dn1, h90, l10;
    reg  signed [16:0] s1;
    reg  signed [15:0] lo1, hi1;
    reg  signed [31:0] ql1, qh1;
    reg         [15:0] i1;
    // S2: extremes, count, sum; the comparator and the 10-90 % watch, their events for S3
    reg                v2, c2, c3, c4;  // S3 clears two clocks after c2: its sums are copied till then
    reg  signed [15:0] mx, mn;
    reg         [16:0] n;
    reg  signed [33:0] sum;
    reg         [31:0] sq2;
    reg         [1:0]  cs;
    reg                have_r, have_f, arm_r, arm_f;
    reg         [15:0] last_r, last_f, st_r, st_f, i2;
    reg                e_rise, e_pw, e_nw, e_rt, e_ft;
    reg         [15:0] d_pw, d_nw, d_rt, d_ft;
    // S3: the sums of squares, edges, widths and times
    reg         [47:0] sumsq;
    reg         [15:0] r_cnt, r_first, r_last, pw_cnt, nw_cnt, rt_cnt, ft_cnt;
    reg         [16:0] pw_sum, nw_sum, rt_sum, ft_sum;
    reg  signed [15:0] f_mx, f_mn;      // the extremes of the picture's passes so far
    // Published, word 0 (MAX) in row 0's bits 15:0. No pass begins before the clock after pub, and its first point
    // comes 8 clocks later at least: begun with pub, it would clear the last row (c4) as it is copied. traces.v's drain
    // keeps the two apart, and tb_live checks it
    wire       [511:0] all = {64'd0, 16'd0, f_mn, f_mx, ft_cnt, 15'd0, ft_sum, rt_cnt, 15'd0, rt_sum,
                              nw_cnt, 15'd0, nw_sum, pw_cnt, 15'd0, pw_sum, r_last, r_first, r_cnt, 15'd0, n,
                              sumsq, {14{sum[33]}}, sum, mn, mx};
    reg         [63:0] set [0:15];
    integer            j;
    assign r_set = set[r_at];
    always @(posedge clk) begin
        if (c_we) set[c_at] <= all[{c_at[2:0], 6'd0} +: 64];
    end
    wire unused = &{1'b0, dqa[5:0], dq[24:23], dq[10:0], ql1[31], qh1[31], lv_sum[0]};
    initial begin
        {lv_max, lv_min, mid, p10, p90, dif, q, hy, upper, lower, dqa, dqb, dq5} = {80'd0, 17'd0, 26'd0, 36'd0, 67'd0};
        lv_unit = 9'd256;
        {v1, c1, up1, dn1, h90, l10, s1, lo1, hi1, ql1, qh1, i1} = {6'd0, 17'd0, 32'd0, 64'd0, 16'd0};
        for (j = 0; j < 16; j = j + 1) set[j] = 64'd0;
        {v2, c2, c3, c4, mx, mn, n, sum, sq2, cs} = {4'b0000, MIN16, MAX16, 17'd0, 34'd0, 32'd0, UNK};
        {have_r, have_f, arm_r, arm_f, last_r, last_f, st_r, st_f, i2} = {4'd0, 80'd0};
        {e_rise, e_pw, e_nw, e_rt, e_ft, d_pw, d_nw, d_rt, d_ft} = {5'd0, 64'd0};
        {sumsq, r_cnt, r_first, r_last, pw_cnt, nw_cnt, rt_cnt, ft_cnt} = {48'd0, 112'd0};
        {pw_sum, nw_sum, rt_sum, ft_sum} = 68'd0;
        {f_mx, f_mn} = 32'd0;
    end
    // A time's count stops at FFFF (a flat signal has one a point; edges and widths need two points each), which is looked
    // up a clock ahead: the fall times' compare and adder in one clock missed 8 ns
    function up(input [15:0] c, input e);       // counts on after this clock, e an event in it
        up = !(&c[15:1] && (c[0] || e));
    endfunction
    reg                rt_up, ft_up;
    initial {rt_up, ft_up} = 2'b11;
    always @(posedge clk) begin
        // Levels: mid = (MAX + MIN) / 2, hysteresis the larger of 1/8 the range and a count, 10 % at 205 / 2048
        dif <= {lv_max[15], lv_max} - {lv_min[15], lv_min};
        mid <= lv_sum[16:1];
        hy  <= dif[16:3] < {5'd0, lv_unit} ? {4'd0, lv_unit} : dif[15:3];
        dqa <= {dif, 7'd0} + {1'b0, dif, 6'd0};
        dq5 <= {2'd0, dif, 2'd0} + {4'd0, dif};
        dqb <= {1'b0, dif, 3'd0} + dq5;
        q   <= dq[23:11];
        upper <= {{2{mid[15]}}, mid} + {5'd0, hy};
        lower <= {{2{mid[15]}}, mid} - {5'd0, hy};
        p10 <= lv_min + {3'd0, q};
        p90 <= lv_max - {3'd0, q};
        // S1
        {v1, c1, i1, lo1, hi1} <= {v, clr, idx, lo, hi};
        up1 <= $signed({{2{hi[15]}}, hi}) >= upper;
        dn1 <= $signed({{2{lo[15]}}, lo}) <= lower;
        h90 <= hi >= p90;
        l10 <= lo <= p10;
        s1  <= {lo[15], lo} + {hi[15], hi};
        ql1 <= lo * lo;
        qh1 <= hi * hi;
        // S2
        {v2, c2, c3, c4, i2} <= {v1, c1, c2, c3, i1};
        {e_rise, e_pw, e_nw, e_rt, e_ft} <= 5'd0;
        sq2 <= {1'b0, ql1[30:0]} + {1'b0, qh1[30:0]};
        if (v1) begin
            if (hi1 > mx) mx <= hi1;
            if (lo1 < mn) mn <= lo1;
            n   <= n + 17'd1;
            sum <= sum + {{17{s1[16]}}, s1};
            // a rise when high passes the upper level, a fall when low passes the lower; unknown until either
            if (cs == HIGH && dn1) begin
                {cs, last_f, have_f} <= {LOW, i1, 1'b1};
                {e_pw, d_pw} <= {have_r, i1 - last_r};
            end else if (cs == LOW && up1) begin
                {cs, last_r, have_r, e_rise} <= {HIGH, i1, 2'b11};
                {e_nw, d_nw} <= {have_f, i1 - last_f};
            end else if (cs == UNK) begin
                cs <= dn1 ? LOW : up1 ? HIGH : UNK;
            end
            // a rise time ends at high >= 90 %, then one starts again at low <= 10 % (the last such point counts)
            if (arm_r && h90) {e_rt, d_rt, arm_r} <= {1'b1, i1 - st_r, 1'b0};
            if (l10) {arm_r, st_r} <= {1'b1, i1};
            if (arm_f && l10) {e_ft, d_ft, arm_f} <= {1'b1, i1 - st_f, 1'b0};
            if (h90) {arm_f, st_f} <= {1'b1, i1};
        end
        if (c1) begin
            {mx, mn, n, sum} <= {MIN16, MAX16, 17'd0, 34'd0};
            {cs, have_r, have_f, arm_r, arm_f} <= {UNK, 4'd0};
        end
        // S3
        if (v2) sumsq <= sumsq + {16'd0, sq2};
        if (e_rise) begin
            r_cnt <= r_cnt + 16'd1;
            if (r_cnt == 16'd0) r_first <= i2;
            r_last <= i2;
        end
        if (e_pw) {pw_sum, pw_cnt} <= {pw_sum + {1'b0, d_pw}, pw_cnt + 16'd1};
        if (e_nw) {nw_sum, nw_cnt} <= {nw_sum + {1'b0, d_nw}, nw_cnt + 16'd1};
        if (e_rt) {rt_sum, rt_cnt} <= {rt_sum + {1'b0, d_rt}, rt_cnt + {15'd0, rt_up}};
        if (e_ft) {ft_sum, ft_cnt} <= {ft_sum + {1'b0, d_ft}, ft_cnt + {15'd0, ft_up}};
        {rt_up, ft_up} <= c4 ? 2'b11 : {up(rt_cnt, e_rt), up(ft_cnt, e_ft)};
        if (c4) begin
            {sumsq, r_cnt, r_first, r_last, pw_cnt, nw_cnt, rt_cnt, ft_cnt} <= 160'd0;
            {pw_sum, nw_sum, rt_sum, ft_sum} <= 68'd0;
        end
        // The picture's extremes
        if (over) begin
            if (!with_prev || mx > f_mx) f_mx <= mx;
            if (!with_prev || mn < f_mn) f_mn <= mn;
        end
        if (pub && n != 17'd0) {lv_max, lv_min, lv_unit} <= {mx, mn, unit};
        if (rst) begin
            {v1, c1, v2, c2, c3, c4, e_rise, e_pw, e_nw, e_rt, e_ft} <= 11'd0;
            {lv_max, lv_min, lv_unit} <= {32'd0, 9'd256};
        end
    end
endmodule
