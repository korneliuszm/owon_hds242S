// The band-limited curve through a record's points, for trace_cols: 1,201 values, one each quarter column from START on,
// each from the 16 points about it (tools/sinc_coef.py's table; the end points repeat past the record's ends). Eight clocks
// of two products a channel make a value, twelve with its preparation.
module trace_sinc (
    input                    clk,
    input                    rst,
    input                    stop,      // no pass: nothing runs, nothing comes out
    input                    start,     // one clock, with the four below
    input signed      [36:0] at,        // the first value's place, 1/65536 point
    input             [23:0] step,      // points a column, 8.16, at most one
    input             [16:0] points,    // in the record
    input signed      [20:0] from,      // the first point that will come: 7 before at's, or 0
    output reg               room,      // takes a point; it may come in this clock
    input                    we,
    input signed      [15:0] a,
    input signed      [15:0] b,
    output reg               v,         // one clock: a value
    output reg               ok,        // it lies in the record
    output reg signed [15:0] qa,
    output reg signed [15:0] qb
);
`include "trace_sinc_coef.vh"
    localparam [10:0] VALUES = 11'd1201;
    localparam signed [38:0] HALF_PHASE = 39'sd2048;
    reg  [31:0] ring0 [0:15], ring1 [0:15];     // the last 16 points at their index's low bits, twice: two reads a clock
    reg  signed [20:0] top, last;               // the newest point here, the record's last one
    reg         w1;
    reg  signed [15:0] wa1, wb1;
    // A value's preparation: set takes its place, chk what it needs, chk2 whether it lies in the record; need waits for its
    // last point; run reads two points a clock
    reg  signed [38:0] pos;                     // the next value's place and half a phase, 1/262144 point
    reg  [23:0] stp;
    reg  [10:0] left;                           // values still to begin
    reg  signed [20:0] t, i0, i1, want;         // the point at or before the place, the two read, the last wanted
    reg  [5:0]  ph;
    reg         set, chk, chk2, in, need, run, mir, one;
    reg  [2:0]  n;
    // The stages, a clock each: A addresses, B coefficients, C the multipliers' input registers, which TD keeps beside them,
    // so nothing but a register or the ring comes before, P products, S their sums; then E adds them up. B's lookup has the
    // taps' order in it: registered bare, TD makes it a block RAM, and there is none left
    localparam S = 4;
    reg  [S:0]  pv, pz, pl;                     // a product pair; a value's first; its last, or one outside the record
    reg         el, ein;
    reg  [3:0]  a_0, a_1, b_0, b_1;
    reg  [7:0]  a_c;
    reg         a_mir, a_one;
    wire signed [9:0]  even = c_even(a_c), odd = c_odd(a_c);
    reg  signed [10:0] b_c0, b_c1, c_c0, c_c1;
    reg  signed [15:0] c_a0, c_a1, c_b0, c_b1;
    reg  signed [26:0] p_a0, p_a1, p_b0, p_b1;
    reg  signed [27:0] s_a, s_b;
    reg  signed [28:0] e_a, e_b;                // the coefficients' magnitudes add up to under 2.2 x 512
    function signed [15:0] cut(input signed [28:8] s);          // s / 512, rounded half up, within 16 bits
        reg signed [19:0] r;
        begin
            r   = s[28:9] + {19'd0, s[8]};
            cut = r[19:15] == {5{r[19]}} ? r[15:0] : {r[19], {15{!r[19]}}};
        end
    endfunction
    wire        unused = &{1'b0, e_a[7:0], e_b[7:0]};           // below the rounding bit
    integer     j;
    initial begin
        for (j = 0; j < 16; j = j + 1) {ring0[j], ring1[j]} = 64'd0;
        {top, last, w1, wa1, wb1, room} = 76'd0;
        {pos, stp, left, t, i0, i1, want, ph} = {74'd0, 90'd0};
        {set, chk, chk2, in, need, run, mir, one, n} = 11'd0;
        {pv, pz, pl, el, ein, a_0, a_1, b_0, b_1, a_c, a_mir, a_one} = 43'd0;
        {b_c0, b_c1, c_c0, c_c1} = 44'd0;
        {c_a0, c_a1, c_b0, c_b1, p_a0, p_a1, p_b0, p_b1, s_a, s_b, e_a, e_b} = {64'd0, 108'd0, 114'd0};
        {v, ok, qa, qb} = 34'd0;
    end
    always @(posedge clk) begin
        // Points in, up to the eighth after the value's own
        w1 <= we;
        {wa1, wb1} <= {a, b};
        if (we) top <= top + 21'sd1;
        if (w1) {ring0[top[3:0]], ring1[top[3:0]]} <= {2{wa1, wb1}};
        room <= need && !we && !room && top < want;
        // A value
        set  <= ((run && n == 3'd7) || (chk2 && !in)) && left != 11'd0;
        chk  <= set;
        chk2 <= chk;
        if (set) begin
            {t, ph} <= pos[38:12];
            pos  <= pos + {15'd0, stp};
            left <= left - 11'd1;
        end
        if (chk) begin
            in   <= !t[20] && (ph == 6'd0 ? t <= last : t < last);
            want <= t + 21'sd8 > last ? last : t + 21'sd8;
            {i0, i1} <= {t - 21'sd7, t - 21'sd6};
            {mir, one} <= {ph > 6'd32, ph == 6'd0};
        end
        if (chk2) need <= in;
        if (need && top >= want && !we && !w1) {need, run, n} <= {2'b01, 3'd0};
        if (run) begin
            n  <= n + 3'd1;
            i0 <= i0 + 21'sd2;
            i1 <= i1 + 21'sd2;
            if (n == 3'd7) run <= 1'b0;
        end
        pv <= {pv[S-1:0], run};
        pz <= {pz[S-1:0], n == 3'd0};
        pl <= {pl[S-1:0], (run && n == 3'd7) || (chk2 && !in)};
        // A: phases past the middle are those before it, turned round
        a_0 <= i0[20] ? 4'd0 : i0 > last ? last[3:0] : i0[3:0];
        a_1 <= i1[20] ? 4'd0 : i1 > last ? last[3:0] : i1[3:0];
        a_c <= mir ? {5'd0 - ph[4:0], ~n} : {ph[4:0], n};
        {a_mir, a_one} <= {mir, one};
        // B: phase 0 is the point itself, 1 x the eighth
        {b_0, b_1} <= {a_0, a_1};
        b_c0 <= a_one ? 11'sd0 : a_mir ? {odd[9], odd} : {even[9], even};
        b_c1 <= a_one ? (a_c[2:0] == 3'd3 ? 11'sd512 : 11'sd0) : a_mir ? {even[9], even} : {odd[9], odd};
        // C, P, S, E
        {c_c0, c_c1} <= {b_c0, b_c1};
        {c_a0, c_b0} <= ring0[b_0];
        {c_a1, c_b1} <= ring1[b_1];
        p_a0 <= c_a0 * c_c0;
        p_a1 <= c_a1 * c_c1;
        p_b0 <= c_b0 * c_c0;
        p_b1 <= c_b1 * c_c1;
        s_a <= {p_a0[26], p_a0} + {p_a1[26], p_a1};
        s_b <= {p_b0[26], p_b0} + {p_b1[26], p_b1};
        if (pv[S]) begin
            e_a <= (pz[S] ? 29'sd0 : e_a) + {s_a[27], s_a};
            e_b <= (pz[S] ? 29'sd0 : e_b) + {s_b[27], s_b};
        end
        {el, ein} <= {pl[S], pv[S]};
        v <= el;
        if (el) {ok, qa, qb} <= {ein, cut(e_a[28:8]), cut(e_b[28:8])};
        if (start) begin
            pos  <= {at, 2'd0} + HALF_PHASE;
            stp  <= step;
            last <= {4'd0, points} - 21'sd1;
            top  <= from - 21'sd1;
            left <= VALUES;
            set  <= 1'b1;
        end
        if (rst || stop) {set, chk, chk2, need, run, room, w1, pl, el, v} <= 14'd0;
    end
endmodule
