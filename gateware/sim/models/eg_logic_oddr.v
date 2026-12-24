// Simulation model of Anlogic's DDR output register: d0 in the clock's high half, d1 in the low half that follows; rst
// clears it at once.
`timescale 1ns/1ps
module EG_LOGIC_ODDR #(parameter ASYNCRST = "ENABLE") (
    output q,
    input  clk,
    input  d1,
    input  d0,
    input  rst
);
    reg h, l, l2;
    initial {h, l, l2} = 3'b000;
    always @(posedge clk or posedge rst) {h, l} <= rst ? 2'b00 : {d0, d1};
    always @(negedge clk or posedge rst) l2 <= rst ? 1'b0 : l;
    assign #0.1 q = clk ? h : l2;
    wire unused = ASYNCRST == "ENABLE";
endmodule
