// Measurements of each shown trace pass and the two frequency counters, read through MEAS_IDX and MEAS_DATA
// (docs/gateware-registers.md "Measurements"). Counter CH1 takes lane A, CH2 lane B, with that channel's levels.
`include "fh_regs.vh"
module meas #(parameter [16:0] MS = 17'd125000) (      // clocks a millisecond
    input               clk,
    input               rst,
    input               wr,
    input      [7:0]    wa,
    input      [15:0]   wd,
    input      [7:0]    ra,
    input               rd_end,
    output reg [15:0]   rd,
    input               go,             // trace_cols: a pass begins
    input      [8:0]    unit,           // as it does: a count in its record's points, 1 to 256
    input               take,           // a point in view, and its channels' {low, high}
    input               ea,
    input               eb,
    input      [15:0]   al,
    input      [15:0]   ah,
    input      [15:0]   bl,
    input      [15:0]   bh,
    input               over,           // a pass ends whole; with_prev: it joins those before in a picture
    input               with_prev,
    input               done,           // the pass is shown: the clock after over at the earliest
    input        [7:0]  hyst,           // the trigger's TRG_HYST, as written: the counters' hysteresis, 12 at least
    input signed [7:0]  s_a,            // the live samples, after the vertical scaling
    input signed [7:0]  s_b
);
    // S0: the point; its index among those in view is cnt, which counts the points S0 held (off take's long path)
    reg         c0, t0, va0, vb0;
    reg  [15:0] al0, ah0, bl0, bh0, cnt;
    reg  [8:0]  unit0;                  // the pass's, till the next begins
    wire [63:0] w_a, w_b;
    initial {c0, t0, va0, vb0, al0, ah0, bl0, bh0, cnt, unit0} = {4'd0, 80'd0, 9'd256};
    always @(posedge clk) begin
        {c0, t0, va0, vb0} <= {go, take, take && ea, take && eb};
        {al0, ah0, bl0, bh0} <= {al, ah, bl, bh};
        cnt <= c0 ? 16'd0 : cnt + {15'd0, t0};
        if (go) unit0 <= unit;
        if (rst) {c0, t0, va0, vb0} <= 4'd0;
    end
    // Published in two banks of LUT memory: at done the hidden one shows and takes the pass's seven rows, one a clock.
    // So row k follows SEQ by k clocks, far sooner than a read of SEQ, a write of MEAS_IDX and a read can reach it
    reg  [6:0]  idx;                    // MEAS_IDX
    reg  [2:0]  c_row;
    reg         bank, some;             // some: a set was published since the reset
    wire        c_we = done || c_row != 3'd0;
    wire [3:0]  c_at = {bank ^ done, c_row}, r_at = {bank, idx[4:2]};
    initial {c_row, bank, some} = 5'd0;
    always @(posedge clk) begin
        if (c_we) c_row <= c_row == 3'd6 ? 3'd0 : c_row + 3'd1;
        if (done) {bank, some} <= {!bank, 1'b1};
        if (rst) {c_row, bank, some} <= 5'd0;
    end
    meas_chan ch_a (.clk(clk), .rst(rst), .clr(c0), .v(va0), .lo(al0), .hi(ah0), .idx(cnt), .unit(unit0),
                    .over(over), .with_prev(with_prev), .pub(done), .c_we(c_we), .c_at(c_at), .r_at(r_at),
                    .r_set(w_a));
    meas_chan ch_b (.clk(clk), .rst(rst), .clr(c0), .v(vb0), .lo(bl0), .hi(bh0), .idx(cnt), .unit(unit0),
                    .over(over), .with_prev(with_prev), .pub(done), .c_we(c_we), .c_at(c_at), .r_at(r_at),
                    .r_set(w_b));

    // The counters' gate: GATE milliseconds, 0 counting as 1; their levels, lane A's in bits 7:0
    reg  [15:0] gate, ms, seq, f_lvl;
    reg  [7:0]  f_gap;
    reg  [16:0] pre;
    reg         g_end, tick, full;      // tick and full a clock ahead: ms moves only with tick
    wire [15:0] g_seq_a, g_seq_b;
    wire [31:0] g_edges_a, g_edges_b;
    wire [33:0] g_clocks_a, g_clocks_b;
    initial {gate, ms, seq, pre, g_end, f_lvl, f_gap} = {16'd100, 32'd0, 17'd0, 1'b0, 16'd0, 8'd12};
    initial {tick, full} = 2'b00;
    always @(posedge clk) begin
        f_gap <= hyst < 8'd12 ? 8'd12 : hyst;
        pre   <= tick ? 17'd0 : pre + 17'd1;
        tick  <= pre == MS - 17'd2;
        full  <= ms + 16'd1 >= (gate == 16'd0 ? 16'd1 : gate);
        g_end <= tick && full;
        if (tick) ms <= full ? 16'd0 : ms + 16'd1;
        if (done) seq <= seq + 16'd1;
        if (wr && wa == `R_FREQ_GATE) gate <= wd;
        if (wr && wa == `R_FREQ_LEVEL) f_lvl <= wd;
        if (rst) {gate, ms, seq, pre, g_end, f_lvl, tick} <= {16'd100, 32'd0, 17'd0, 1'b0, 16'd0, 1'b0};
    end
    freq ctr_a (.clk(clk), .rst(rst), .s(s_a), .level(f_lvl[7:0]), .gap(f_gap), .gate_end(g_end), .seq(g_seq_a),
                .edges(g_edges_a), .clocks(g_clocks_a));
    freq ctr_b (.clk(clk), .rst(rst), .s(s_b), .level(f_lvl[15:8]), .gap(f_gap), .gate_end(g_end), .seq(g_seq_b),
                .edges(g_edges_b), .clocks(g_clocks_b));

    // The port: 128 words, each channel's 27 at 0 and 32, the counters' 6 at 64 and 72; others read 0
    wire [255:0]  f_all = {32'd0, 14'd0, g_clocks_b, g_edges_b, g_seq_b, 32'd0, 14'd0, g_clocks_a, g_edges_a, g_seq_a};
    reg  [63:0]   g;                    // idx's row of a channel's set, and its counters' word
    reg  [15:0]   f_word, word;
    initial {idx, g, f_word, word, rd} = {7'd0, 64'd0, 48'd0};
    always @(posedge clk) begin
        if (wr && wa == `R_MEAS_IDX) idx <= wd[6:0];
        else if (rd_end && ra == `R_MEAS_DATA) idx <= idx + 7'd1;
        g <= !some || idx[6] || idx[4:2] == 3'd7 ? 64'd0 : idx[5] ? w_b : w_a;
        f_word <= idx[6:4] == 3'b100 ? f_all[{idx[3:0], 4'd0} +: 16] : 16'd0;
        word <= g[{idx[1:0], 4'd0} +: 16] | f_word;         // two clocks from idx
        case (ra)
            `R_MEAS_SEQ:  rd <= seq;
            `R_MEAS_IDX:  rd <= {9'd0, idx};
            `R_MEAS_DATA: rd <= word;
            `R_FREQ_GATE: rd <= gate;
            `R_FREQ_LEVEL: rd <= f_lvl;
            default:      rd <= 16'd0;
        endcase
        if (rst) idx <= 7'd0;
    end
endmodule
