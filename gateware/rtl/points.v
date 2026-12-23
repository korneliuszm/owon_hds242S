// The 600 screen points: each column's span as {highest, lowest} top byte per channel, written by trace_cols into the
// bank not shown and swapped with the column store, so POINTS_DATA gives what the screen shows.
`include "fh_regs.vh"
module points (
    input             clk,
    input             rst,
    input             wr,
    input      [7:0]  wa,
    input      [9:0]  wd,
    input      [7:0]  ra,
    input             rd_end,
    output reg [15:0] rd,
    input             we,
    input      [8:0]  wcol,
    input      [15:0] wd_a,
    input      [15:0] wd_b,
    input             swap,             // trace_layer's: a pass is in
    // CH2's rows of the last capture, for trace_layer: in the words past column 299, columns 0-211 in CH2's banks at the
    // column's complement, the others in CH1's at column + 128. Written to the bank shown, read from the one not shown:
    // neither port of the two has other work, and the swap turns the one into the other
    input             l_we,
    input      [8:0]  l_wcol,
    input      [15:0] l_wd,
    input      [8:0]  l_col,
    output     [15:0] l_q               // a clock after l_col
);
    // Each channel's two banks, 512 x 16, one ERAM9K each
    reg  [15:0] a0 [0:511], a1 [0:511], b0 [0:511], b1 [0:511];
    reg  [15:0] qa0, qa1, qb0, qb1;
    reg         front, ch, past, was_front, was_hi;
    wire        w_hi = l_wcol >= 9'd212;
    wire [8:0]  w_at = w_hi ? l_wcol + 9'd128 : ~l_wcol, r_lo = ~l_col, r_hi = l_col + 9'd128;
    assign l_q = was_hi ? (was_front ? qa0 : qa1) : (was_front ? qb0 : qb1);
    reg  [8:0]  col;
    wire [15:0] q = ch ? (front ? qb1 : qb0) : (front ? qa1 : qa0);
    integer     i;
    initial begin
        for (i = 0; i < 512; i = i + 1) {a0[i], a1[i], b0[i], b1[i]} = {4{16'h807F}};
        {qa0, qa1, qb0, qb1, rd, front, ch, col} = {80'd0, 2'b00, 9'd0};
        {past, was_front, was_hi} = 3'd0;
    end
    always @(posedge clk) begin
        if (front ? we : l_we && w_hi)  a0[front ? wcol : w_at] <= front ? wd_a : l_wd;
        if (front ? we : l_we && !w_hi) b0[front ? wcol : w_at] <= front ? wd_b : l_wd;
        if (front ? l_we && w_hi : we)  a1[front ? w_at : wcol] <= front ? l_wd : wd_a;
        if (front ? l_we && !w_hi : we) b1[front ? w_at : wcol] <= front ? l_wd : wd_b;
        {qa0, qb0} <= {a0[front ? r_hi : col], b0[front ? r_lo : col]};
        {qa1, qb1} <= {a1[front ? col : r_hi], b1[front ? col : r_lo]};
        {past, was_front, was_hi} <= {col >= 9'd300, front, l_col >= 9'd212};
        if (swap) front <= !front;
        if (wr && wa == `R_POINTS_IDX) {ch, col} <= wd;
        else if (rd_end && ra == `R_POINTS_DATA) begin      // column 299 goes on to the other channel's 0
            col <= col == 9'd299 ? 9'd0 : col + 9'd1;
            if (col == 9'd299) ch <= !ch;
        end
        case (ra)
            `R_POINTS_IDX:  rd <= {6'd0, ch, col};
            `R_POINTS_DATA: rd <= past ? 16'h807F : q;      // no span past the last column
            default:        rd <= 16'd0;
        endcase
        if (rst) {front, ch, col} <= 11'd0;
    end
endmodule
