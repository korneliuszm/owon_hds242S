// One half of the ADC through vertical.v's arithmetic.
module vertical_half (
    input                    clk,
    input      signed [7:0]  in,
    input      signed [7:0]  offset,
    input             [7:0]  clip,
    input      signed [11:0] trim,
    input                    gnd,
    input      signed [7:0]  pos,
    output reg signed [7:0]  out
);
    reg  signed [8:0]  sum, cut;
    reg  signed [20:0] product, held;
    wire signed [8:0]  top = {1'b0, clip};
    wire signed [10:0] scaled = held[20:10];
    initial begin
        sum     = 9'sd0;
        cut     = 9'sd0;
        product = 21'sd0;
        held    = 21'sd0;
        out     = 8'sd0;
    end
    always @(posedge clk) begin
        sum     <= {in[7], in} + {offset[7], offset};
        cut     <= sum > top ? top : sum < -top ? -top : sum;
        product <= cut * trim;
        held    <= product;
        out     <= gnd ? pos : scaled > 11'sd127 ? 8'sd127 : scaled < -11'sd128 ? -8'sd128 : scaled[7:0];
    end
    wire unused = &{1'b0, held[9:0]};
endmodule
