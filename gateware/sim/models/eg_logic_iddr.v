// Simulation model of Anlogic's DDR input register, PIPED: q0 what the last rising edge but one took, q1 the
// falling edge after it, half a period newer.
`timescale 1ns/1ps
module EG_LOGIC_IDDR #(parameter ASYNCRST = "ENABLE", parameter PIPEMODE = "PIPED") (
    output reg q0,
    output reg q1,
    input      clk,
    input      d,
    input      rst
);
    reg r, f;
    initial {q0, q1, r, f} = 4'b0000;
    always @(negedge clk) f <= d;
    always @(posedge clk) {q0, q1, r} <= {r, f, d};
    wire unused = &{1'b0, rst};
endmodule
