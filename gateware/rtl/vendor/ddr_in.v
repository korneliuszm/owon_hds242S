// A byte through the pads' DDR input registers: a rising edge's sample, and the falling edge's after it, 4 ns newer.
module ddr_in (
    input        clk,
    input  [7:0] pin,
    output [7:0] rise,
    output [7:0] fall
);
    genvar i;
    generate for (i = 0; i < 8; i = i + 1) begin : bit_
        EG_LOGIC_IDDR #(.ASYNCRST("DISABLE"), .PIPEMODE("PIPED")) ddr (.q0(rise[i]), .q1(fall[i]), .clk(clk),
                        .d(pin[i]),
                                                                       .rst(1'b0));
    end endgenerate
endmodule
