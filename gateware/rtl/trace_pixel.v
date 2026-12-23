// One position's colour below the MCU's frame: the references over CH1 over CH2 over the graticule over the rows the
// traces have reached and the picture's other captures (half as bright) over black (stock's screenshots; the references as FreeHDS draws them under
// stock, over its traces). x, y pass through every place in order (the pattern counts steps); colour 5 clocks on, with
// q up to 3 on.
module trace_pixel (
    input             clk,
    input      [8:0]  x,
    input      [7:0]  y,
    output     [8:0]  col,              // the column to read; its {top, bottom} rows in qa, qb a clock or more later
    input      [15:0] qa,
    input      [15:0] qb,
    input      [1:0]  show,             // CH1, CH2
    input             grid,
    input      [15:0] c_ch1,            // stock's colours: C2, C3, CD for dots and axes, C7 for border and ticks
    input      [15:0] c_ch2,
    input      [15:0] c_dot,
    input      [15:0] c_edge,
    input      [15:0] qr0,              // the reference slots' {top, bottom} rows, as qa
    input      [15:0] qr1,
    input      [1:0]  r_show,
    input      [15:0] c_ref,
    input      [15:0] qpa,              // the rows CH1 and CH2 have reached, as qa; shown
    input      [15:0] qpb,
    input             p_show,
    input      [15:0] qla,              // the last capture's rows, bright where l_ok, qa's then dim
    input      [15:0] qlb,
    input             l_ok,
    output reg [15:0] below
);
    reg  [8:0]  px;
    reg  [7:0]  py;
    reg         x10, y19;               // px is 10, py 19: the column and the row of the border
    reg         cx, cy;                 // the lowest bits a clock ago: each move is by one, as far as the counts go
    reg  [2:0]  x5, y5;                 // place within 5 and 25 pixels from the border's column and row
    reg  [4:0]  x25, y25;
    reg         ax, ay, bx, by, sx, sy, tx, ty, x0, y0, dx, dy;     // the compares the graticule is made from
    reg         in1;
    reg  [1:0]  on4, was4;
    reg         ref4;
    reg         edge4, dot4;
    initial begin
        {px, py, cx, cy, x5, y5, x25, y25} = {19'd0, 16'd0};
        {x10, y19} = 2'b00;
        {ax, ay, bx, by, sx, sy, tx, ty, x0, y0, dx, dy} = 12'd0;
        {in1, on4, was4, ref4, edge4, dot4, below} = {1'b0, 7'd0, 16'd0};
    end
    assign col = px - 9'd11;
    wire        in_a  = py >= qa[15:8]  && py <= qa[7:0],  in_b  = py >= qb[15:8]  && py <= qb[7:0];
    wire        in_pa = py >= qpa[15:8] && py <= qpa[7:0], in_pb = py >= qpb[15:8] && py <= qpb[7:0];
    wire        in_la = py >= qla[15:8] && py <= qla[7:0], in_lb = py >= qlb[15:8] && py <= qlb[7:0];
    always @(posedge clk) begin
        // 1: the position; 2: where it sits in the graticule's pattern
        {px, py, x10, y19} <= {x, y, x == 9'd10, y == 8'd19};
        {cx, cy} <= {px[0], py[0]};
        if (px[0] != cx) begin
            x5  <= x10 || x5 == 3'd4 ? 3'd0 : x5 + 3'd1;
            x25 <= x10 || x25 == 5'd24 ? 5'd0 : x25 + 5'd1;
        end
        if (py[0] != cy) begin
            y5  <= y19 || y5 == 3'd4 ? 3'd0 : y5 + 3'd1;
            y25 <= y19 || y25 == 5'd24 ? 5'd0 : y25 + 5'd1;
        end
        // 2, 3: the graticule's parts (the column's spans are read meanwhile): the area, the border's lines, their length
        ax <= px >= 9'd11 && px <= 9'd310;
        ay <= py >= 8'd20 && py <= 8'd219;
        bx <= px == 9'd10 || px == 9'd311;
        by <= py == 8'd19 || py == 8'd220;
        sx <= px >= 9'd10 && px <= 9'd311;
        sy <= py >= 8'd19 && py <= 8'd220;
        // ticks along the rows' and the columns' ends; the area's last column and row take none across them, nor dots
        tx <= (px <= 9'd12 || px >= 9'd309) && py != 8'd219;
        ty <= (py <= 8'd21 || py >= 8'd218) && px != 9'd310;
        {x0, y0} <= {x5 == 3'd0, y5 == 3'd0};
        dx <= (x25 == 5'd0 || (px >= 9'd159 && px <= 9'd161)) && px != 9'd310 && py != 8'd219;
        dy <= (y25 == 5'd0 || (py >= 8'd118 && py <= 8'd120)) && px != 9'd310 && py != 8'd219;
        in1   <= ax && ay;
        // 4: the graticule; within a span
        edge4 <= grid && ((bx && sy) || (by && sx) || (in1 && ((ty && x0) || (tx && y0))));
        dot4  <= grid && in1 && ((dx && y0) || (dy && x0));
        on4   <= {in1 && show[1] && (l_ok ? in_lb : in_b), in1 && show[0] && (l_ok ? in_la : in_a)};
        was4  <= {in1 && show[1] && (p_show && in_pb || l_ok && in_b), in1 && show[0] && (p_show && in_pa || l_ok && in_a)};
        ref4  <= in1 && ((r_show[0] && py >= qr0[15:8] && py <= qr0[7:0]) ||
                         (r_show[1] && py >= qr1[15:8] && py <= qr1[7:0]));
        // 5: the colour
        below <= ref4 ? c_ref : on4[0] ? c_ch1 : on4[1] ? c_ch2 : edge4 ? c_edge : dot4 ? c_dot :
                 was4[0] ? {1'b0, c_ch1[15:1]} & 16'h7BEF : was4[1] ? {1'b0, c_ch2[15:1]} & 16'h7BEF : 16'h0000;
    end
endmodule
