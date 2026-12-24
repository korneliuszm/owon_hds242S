// The panel's timing with the counts of stock's V8 image (docs/gateware-registers.md "The panel's timing"); it runs by
// itself. The other lines change 5 clocks before the pixel clock rises and 5 after it falls: either edge can sample.
module panel #(
    parameter [4:0] CLKS = 5'd19,           // 125 MHz / 19 = 6.58 MHz, 66.5 frames a second; stock's *likely* 6.49
    parameter [4:0] RISE = 5'd5,
    parameter [4:0] FALL = 5'd14,
    // A line from HSYNC's rise, a frame from the line VSYNC rises with; both syncs high for 4, low else. Parameters only
    // for the host tests' short frame (sim/host/fh_host.v)
    parameter [8:0] H_TOTAL = 9'd375, H_FIRST = 9'd49,
    parameter [8:0] V_TOTAL = 9'd264, V_FIRST = 9'd16
) (
    input             clk,
    input             rst,
    input             live,         // low, clock or not: every output low
    // the frame, pixel by pixel
    output reg        start,
    input             valid,
    output            ready,
    input      [15:0] rgb,
    output reg        pin_clk,
    output reg        pin_hsync,
    output reg        pin_vsync,
    output reg        pin_de,
    output reg [15:0] pin_rgb,
    output     [8:0]  x,            // the next pixel's place on the screen, held until it goes out
    output     [7:0]  y
);
    localparam [8:0] H_SYNC = 9'd4, H_SHOWN = 9'd320, V_SYNC = 9'd4, V_SHOWN = 9'd240;
    reg [4:0] n;
    reg [8:0] h;
    reg [8:0] v;
    reg       tick;                         // n is 0, registered as h_end is: off the counters' paths
    reg       rst1;                         // rst a clock later, as live is: the first line's HSYNC whole
    reg       h_end;                        // h is the line's last
    wire      shown = h >= H_FIRST && h < H_FIRST + H_SHOWN && v >= V_FIRST && v < V_FIRST + V_SHOWN;
    reg       shown1;                       // shown, settled long before the next tick: off ready's and the pins' paths
    assign ready = tick && shown1;
    wire [8:0] row = v - V_FIRST;
    wire unused = row[8];
    assign x = h - H_FIRST;
    assign y = row[7:0];                    // 240 and up outside the picture
    initial begin
        n = 5'd0;
        {tick, h_end, rst1} = 3'b101;
        shown1 = 1'b0;
        h = 9'd0;
        v = 9'd0;
        {start, pin_clk, pin_hsync, pin_vsync, pin_de} = 5'd0;
        pin_rgb = 16'd0;
    end
    always @(posedge clk) begin
        n     <= n == CLKS - 5'd1 ? 5'd0 : n + 5'd1;
        tick  <= n == CLKS - 5'd1;           // n is 0 next
        h_end <= h == H_TOTAL - 9'd1;
        shown1 <= shown;
        // 16 lines (0.91 ms) ahead of the first pixel: a trace pass, 0.53 ms at most, is in before the picture begins
        start <= tick && h == 9'd0 && v == 9'd0;
        if (tick) begin
            h <= h_end ? 9'd0 : h + 9'd1;
            if (h_end) v <= v == V_TOTAL - 9'd1 ? 9'd0 : v + 9'd1;
        end
        rst1 <= rst;
        if (rst1) begin
            n <= 5'd0;
            tick <= 1'b1;
            h <= 9'd0;
            v <= 9'd0;
            start <= 1'b0;
        end
    end
    always @(posedge clk or negedge live)
        if (!live) begin
            {pin_clk, pin_hsync, pin_vsync, pin_de} <= 4'd0;
            pin_rgb <= 16'd0;
        end else begin
            pin_clk <= n >= RISE && n < FALL;
            if (tick) begin
                pin_hsync <= h < H_SYNC;
                pin_vsync <= v < V_SYNC;
                pin_de    <= shown1;
                pin_rgb   <= shown1 && valid ? rgb : 16'd0;
            end
        end
endmodule
