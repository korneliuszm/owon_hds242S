// A clock on a pad through the pad's DDR register: high in the first half of each period, or with late in the second.
// on and late pass two registers in the pad's clock (late changes only with on low); without lock the pad is low.
module clock_out (
    input  clk,
    input  alive,
    input  on,
    input  late,
    output pin
);
    reg [1:0] d, s1, s2;
    reg       on3;                  // on a clock behind late, which may change with on's rise
    initial {d, s1, s2, on3} = 7'd0;
    always @(posedge clk) begin
        s1  <= {on, late};
        s2  <= s1;
        on3 <= s2[1];
        d   <= {on3 && s2[0], on3 && !s2[0]};
    end
    EG_LOGIC_ODDR #(.ASYNCRST("ENABLE")) ddr (.q(pin), .clk(clk), .d0(d[0]), .d1(d[1]), .rst(!alive));
endmodule
