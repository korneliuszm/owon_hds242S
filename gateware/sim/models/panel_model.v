// A panel that accepts the timing of stock's V8 image and nothing else (docs/gateware-registers.md "The panel's
// timing"). It samples on both edges of the pixel clock, which must agree, rebuilds the picture, and decodes the
// setup port, whose clock and data rest high between words.
`timescale 1ns/1ps
module panel_model #(parameter real MIN_NS = 30.0, parameter integer H_TOTAL = 375, H_FIRST = 49) (
    input        px_clk, hsync, vsync, de, reset, cs, scl, sda,
    input [15:0] rgb
);
    integer    errors, frames, words, h, v, shown, n;
    reg [15:0] picture [0:76799];
    reg [15:0] word [0:255];
    reg [15:0] bits;
    reg        synced, hs_was, vs_was;
    reg [18:0] at_rise;
    realtime   changed, edge_at, scl_at;
    initial begin
        errors = 0; frames = 0; words = 0; h = 0; v = 0; shown = 0; n = 0;
        synced = 0; hs_was = 0; vs_was = 0;
        changed = 0; edge_at = 0; scl_at = 0;
    end
    task wrong(input [8*40-1:0] what);
        begin
            errors = errors + 1;
            if (errors < 10) $display("panel: %0s at %0t, line %0d clock %0d", what, $realtime, v, h);
        end
    endtask
    always @(hsync, vsync, de, rgb) begin
        changed = $realtime;
        if (reset && synced && $realtime - edge_at < MIN_NS) wrong("a line changes too soon after a clock edge");
    end
    always @(px_clk) if (synced) begin
        if ($realtime - changed < MIN_NS) wrong("a line changes too close before a clock edge");
        if ($realtime - edge_at < MIN_NS) wrong("a short clock phase");
        edge_at = $realtime;
    end
    always @(negedge px_clk) if (synced && at_rise !== {hsync, vsync, de, rgb})
        wrong("the clock's edges see different data");
    always @(posedge px_clk) begin
        at_rise = {hsync, vsync, de, rgb};
        if (!hs_was && hsync) begin
            if (synced && h != H_TOTAL - 1) wrong("line length");
            h = 0;
            if (!vs_was && vsync) begin
                if (synced && (v != 263 || shown != 76800)) wrong("frame length");
                if (synced) frames = frames + 1;
                synced = 1;
                v = 0;
                shown = 0;
            end else v = v + 1;
        end else h = h + 1;
        if (synced) begin
            if (hsync !== (h < 4)) wrong("HSYNC");
            if (vsync !== (v < 4)) wrong("VSYNC");
            if (de !== (h >= H_FIRST && h < H_FIRST + 320 && v >= 16 && v < 256)) wrong("data enable");
            if (de) begin
                picture[shown] = rgb;
                shown = shown + 1;
            end else if (rgb !== 16'd0) wrong("pixels outside the picture");
        end
        hs_was = hsync;
        vs_was = vsync;
    end
    always @(scl, sda, cs) begin
        #0.001 if (reset === 1'b1 && cs === 1'b1 && {scl, sda} !== 2'b11) wrong("the idle port's lines not high");
    end
    always @(negedge cs) begin
        n = 0;
        #0.001 if (reset && scl !== 1'b0) wrong("select falls with the serial clock high");
    end
    always @(posedge scl) begin
        if (!cs) begin
            bits = {bits[14:0], sda};
            n = n + 1;
            if (reset && $realtime - scl_at < 1590) wrong("serial low phase");
        end
        scl_at = $realtime;
    end
    always @(negedge scl) begin
        if (reset && !cs && $realtime - scl_at < 1590) wrong("serial high phase");
        scl_at = $realtime;
    end
    always @(posedge cs) if (reset && $realtime > 0) begin
        if (n != 16) wrong("bits in a transfer");
        word[words % 256] = bits;
        words = words + 1;
    end
endmodule
