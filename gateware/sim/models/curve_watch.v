// For the benches with a trace pass: no value of trace_sinc's replaces one the engine hasn't taken (lost), and how long
// the longest pass with the curve was, in clocks from its start until it may be shown. A capture of half the ring takes
// 16,384, and one following another by itself waits for no pass only while a pass is shorter.
module curve_watch (
    input          clk,
    input          busy,        // trace_cols': a pass runs, with the curve, and is done
    input          curve,
    input          done,
    input          v,           // a value comes; the head waits, and is taken
    input          hv,
    input          hpop,
    output integer lost,
    output integer passes,
    output integer longest
);
    integer clocks;
    initial {lost, passes, longest, clocks} = 128'd0;
    always @(posedge clk) begin
        clocks <= busy ? clocks + 1 : 0;
        if (v && hv && !hpop) lost <= lost + 1;
        if (done && curve) begin
            passes <= passes + 1;
            if (clocks > longest) longest <= clocks;
        end
    end
endmodule
