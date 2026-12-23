// meas.v through the bus at the firmware's timing: a pass's set read back (also at the shortest timing), MEAS_SEQ, a
// pass that ends unshown, values on the levels' edges; then both counters on signals of known frequency, at FREQ_LEVEL
// and TRG_HYST (12 counts at least), near a level with noise inside the hysteresis, with no edges, for gates of 0, 1
// and 2 ms; a slow noisy signal while a pass shows a narrow range, and a reset mid-gate.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_freq;
    reg clk = 0, rst = 1;
    always #4 clk = !clk;
    wire [7:0]  a, wa, ra;
    wire [15:0] d, q, wd, rd_m;
    wire        ne, noe, nwe, oe, wr, rd_end;
    reg  [15:0] rd = 0;
    assign d = oe ? q : 16'hzzzz;
    mcu_bus mcu (.a(a), .d(d), .ne(ne), .noe(noe), .nwe(nwe));
    bus_slave #(.RD_LATENCY(3), .LONG(`R_RD_DATA)) bus (
        .clk(clk), .rst(rst), .pin_a(a), .pin_d(d), .pin_ne(ne), .pin_noe(noe), .pin_nwe(nwe), .pin_q(q), .pin_oe(oe),
        .wr(wr), .wr_addr(wa), .wr_data(wd), .rd_addr(ra), .rd_data(rd), .rd_end(rd_end), .rd_busy());
    always @(posedge clk) rd <= rd_m;           // fh_core's merge
    reg               go = 0, take = 0, ea = 0, eb = 0, done = 0;
    reg        [7:0]  hyst = 8'd12;         // acquire.v's TRG_HYST
    reg        [15:0] al = 0, bl = 0;
    reg signed [7:0]  s [0:1];
    meas mz (.clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(rd_end), .rd(rd_m), .go(go),
             .unit(9'd256), .take(take), .ea(ea), .eb(eb), .al(al), .ah(al), .bl(bl), .bh(bl), .over(1'b0), .with_prev(1'b0),
             .done(done), .hyst(hyst),
             .s_a(s[0]), .s_b(s[1]));

    // Each lane's signal, from the falling edge: 0 a level, 1 a square of a whole period in clocks, 2 a triangle from
    // a 32-bit phase; amplitude and level in ADC counts, and noise up to +-noise
    integer kind [0:1], per [0:1], amp [0:1], lvl [0:1], noise [0:1], cnt [0:1], ln, x, t, nz;
    reg [31:0] step [0:1], ph [0:1];
    initial for (ln = 0; ln < 2; ln = ln + 1) {kind[ln], per[ln], amp[ln], lvl[ln], noise[ln], cnt[ln], step[ln],
                                                ph[ln], s[ln]} = {32'd0, 32'd2, 128'd0, 64'd0, 8'd0};
    always @(negedge clk)
        for (ln = 0; ln < 2; ln = ln + 1) begin
            cnt[ln] = cnt[ln] + 1 >= per[ln] ? 0 : cnt[ln] + 1;
            ph[ln] = ph[ln] + step[ln];
            t = ph[ln][31:24];
            t = ph[ln][31] ? 383 - 2 * t : 2 * t - 128;
            x = kind[ln] == 0 ? lvl[ln] : kind[ln] == 1 ? lvl[ln] + (cnt[ln] < per[ln] / 2 ? amp[ln] : -amp[ln]) :
                t * amp[ln] / 128;
            nz = noise[ln] == 0 ? 0 : $urandom % (2 * noise[ln] + 1);
            x = x + nz - noise[ln];
            s[ln] = x > 127 ? 127 : x < -128 ? -128 : x;
        end
    // a triangle's phase step is set after
    task signal(input integer ln_, input integer k, input integer p, input integer am, input integer lv,
                input integer n_);
        {kind[ln_], per[ln_], amp[ln_], lvl[ln_], noise[ln_], step[ln_]} = {k, p, am, lv, n_, 32'd0};
    endtask

    integer errors = 0, k, i, tries;
    reg [15:0] v, sq0, sq1, want [0:49];
    reg [15:0] w [0:5];
    // A pass of np points from pa and pb (low = high; a channel off has none), shown or not
    reg [15:0] pa [0:7], pb [0:7];
    integer    np, pi;
    task pass_n(input on_a, input on_b, input show);
        begin
            @(posedge clk) #1 go = 1;
            @(posedge clk) #1 go = 0;
            repeat (8) @(posedge clk);
            for (pi = 0; pi < np; pi = pi + 1) begin
                #1 {take, ea, eb, al, bl} = {1'b1, on_a, on_b, pa[pi], pb[pi]};
                @(posedge clk);
            end
            #1 take = 0;
            repeat (6) @(posedge clk);
            #1 done = show;
            @(posedge clk) #1 done = 0;
            repeat (8) @(posedge clk);
        end
    endtask
    task pass(input on_a, input on_b, input [15:0] hi_a, input [15:0] lo_a, input [15:0] hi_b, input [15:0] lo_b,
              input show);
        begin
            {np, pa[0], pa[1], pb[0], pb[1]} = {32'd2, hi_a, lo_a, hi_b, lo_b};
            pass_n(on_a, on_b, show);
        end
    endtask
    // the 50 words against want, through the bus as it is set
    task words(input [8*20:1] how);
        for (k = 0; k < 2; k = k + 1) begin
            mcu.write(`R_MEAS_IDX, 32 * k);
            for (i = 0; i < 25; i = i + 1) begin
                mcu.read(`R_MEAS_DATA, v);
                if (v !== want[25 * k + i]) begin
                    $display("FAIL freq: CH%0d word %0d %h, not %h (%0s)", k + 1, i, v, want[25 * k + i], how);
                    errors = errors + 1;
                end
            end
            mcu.read(`R_MEAS_IDX, v);
            if (v !== 32 * k + 25) begin
                $display("FAIL freq: MEAS_IDX %0d after 25 reads", v);
                errors = errors + 1;
            end
        end
    endtask

    // a counter's six words: SEQ, edges, clocks; read again until SEQ holds through the read
    task counter(input integer ln_, output [15:0] sq, output [31:0] ed, output [47:0] cl);
        begin
            sq1 = 16'hFFFF;
            w[0] = 0;
            for (tries = 0; tries == 0 || (sq1 !== w[0] && tries < 4); tries = tries + 1) begin
                mcu.write(`R_MEAS_IDX, 64 + 8 * ln_);
                for (i = 0; i < 6; i = i + 1) mcu.read(`R_MEAS_DATA, w[i]);
                mcu.write(`R_MEAS_IDX, 64 + 8 * ln_);
                mcu.read(`R_MEAS_DATA, sq1);
            end
            {sq, ed, cl} = {w[0], w[2], w[1], w[5], w[4], w[3]};
        end
    endtask
    reg [15:0] s_now, s_got;
    reg [31:0] e_got;
    reg [47:0] c_got;
    // wait for two gates to end, so the last was all on the signal as set
    task settle;
        begin
            counter(0, s_now, e_got, c_got);
            s_got = s_now;
            while (s_got - s_now < 16'd2) begin
                #50000;
                counter(0, s_got, e_got, c_got);
            end
        end
    endtask
    // edges and clocks against a period of p clocks in a gate of g (none if p is 0): g / p rises, floor or ceil
    task check(input integer ln_, input [8*24:1] what, input integer g, input real p, input real tol);
        real lo_n, got_p;
        begin
            counter(ln_, s_got, e_got, c_got);
            if (p == 0.0) begin
                if (e_got !== 0 || c_got !== 0) begin
                    $display("FAIL freq: %0s: %0d edges in %0d clocks, none wanted", what, e_got, c_got);
                    errors = errors + 1;
                end
            end else begin
                lo_n = g / p;
                got_p = e_got == 0 ? 0.0 : c_got / (1.0 * e_got);
                if (e_got + 1 < $floor(lo_n) || e_got + 1 > $ceil(lo_n) ||
                    (c_got - e_got * p > tol) || (e_got * p - c_got > tol)) begin
                    $display("FAIL freq: %0s: %0d edges in %0d clocks, a period of %0.3f, not %0.3f", what, e_got,
                             c_got, got_p, p);
                    errors = errors + 1;
                end
            end
        end
    endtask

    reg [15:0] s_a_before, s_b_before;
    initial begin
        repeat (20) @(posedge clk);
        #1 rst = 0;
        #100;
        mcu.read(`R_FREQ_GATE, v);
        if (v !== 16'd100) begin
            $display("FAIL freq: FREQ_GATE %0d after reset, not 100", v);
            errors = errors + 1;
        end
        // the first pass: CH1 +-100 counts, CH2 +-50, with the levels of nothing published (256 either side of 0)
        pass(1, 1, 16'h6400, 16'h9C00, 16'h3200, 16'hCE00, 1);
        mcu.read(`R_MEAS_SEQ, v);
        if (v !== 16'd1) begin
            $display("FAIL freq: MEAS_SEQ %0d after one shown pass", v);
            errors = errors + 1;
        end
        // MAX, MIN, SUM, SUMSQ, N, rises, widths, rise times, fall times (one, between the two points)
        for (k = 0; k < 50; k = k + 1) want[k] = 0;
        {want[0], want[1], want[6], want[8], want[22], want[24]} = {16'h6400, 16'h9C00, 16'h9C40, 16'd2, 16'd1, 16'd1};
        {want[25], want[26], want[31], want[33], want[47], want[49]} = {16'h3200, 16'hCE00, 16'h2710, 16'd2, 16'd1,
                                                                        16'd1};
        words("firmware timing");
        mcu.gap_ns = 8.0;                       // the shortest that passed for the bus
        mcu.read_ns = 112.0;
        words("shortest timing");
        mcu.gap_ns = 16.7;
        mcu.read_ns = 141.7;
        // unshown: nothing changes
        pass(1, 1, 16'h1000, 16'h0F00, 16'h1000, 16'h0F00, 0);
        mcu.read(`R_MEAS_SEQ, v);
        mcu.write(`R_MEAS_IDX, 16'd0);
        mcu.read(`R_MEAS_DATA, sq0);
        if (v !== 16'd1 || sq0 !== 16'h6400) begin
            $display("FAIL freq: an unshown pass published: MEAS_SEQ %0d, MAX %h", v, sq0);
            errors = errors + 1;
        end
        // values on the levels' edges: after a pass at 0 they are +-256, 10 % and 90 % 0; CH2 has no points
        pass(1, 1, 16'h0000, 16'h0000, 16'h0000, 16'h0000, 1);
        {np, pa[0], pa[1], pa[2]} = {32'd3, 16'd255, -16'd256, 16'd256};
        {np, pa[3], pa[4], pa[5]} = {32'd6, -16'd255, -16'd256, 16'd256};
        pass_n(1, 0, 1);
        for (k = 0; k < 50; k = k + 1) want[k] = 0;
        // MAX, MIN, SUMSQ 784388, N; rises at 2 and 5; one high of 2, one low of 1; rise and fall times 1 and 1
        {want[0], want[1], want[5], want[6], want[8]} = {16'h0100, 16'hFF00, 16'hF804, 16'h000B, 16'd6};
        {want[10], want[11], want[12], want[13], want[15], want[16], want[18]} = {16'd2, 16'd2, 16'd5, 16'd2, 16'd1,
                                                                                 16'd1, 16'd1};
        {want[19], want[21], want[22], want[24]} = {16'd2, 16'd2, 16'd2, 16'd2};
        {want[25], want[26]} = {16'h8000, 16'h7FFF};
        words("levels' edges");
        pass(1, 1, 16'h6400, 16'h9C00, 16'h3200, 16'hCE00, 1);

        // Counters at FREQ_LEVEL 0 (its reset value), 12 counts of hysteresis
        mcu.read(`R_FREQ_LEVEL, v);
        if (v !== 16'd0) begin
            $display("FAIL freq: FREQ_LEVEL %h after reset", v);
            errors = errors + 1;
        end
        mcu.write(`R_FREQ_GATE, 16'd1);
        signal(0, 1, 250, 100, 0, 0);
        signal(1, 1, 1000, 50, 0, 0);
        settle;
        check(0, "500 kHz, 1 ms", 125000, 250.0, 0.0);
        check(1, "125 kHz, 1 ms", 125000, 1000.0, 0.0);
        signal(0, 1, 2, 100, 0, 0);
        signal(1, 0, 0, 0, 0, 0);
        settle;
        check(0, "62.5 MHz", 125000, 2.0, 0.0);
        check(1, "no signal", 125000, 0.0, 0.0);
        // a triangle of 1234.57 clocks with noise of +-5 counts; CH2 sits at its level with noise of +-5, inside
        // the hysteresis, so no edges
        signal(0, 2, 0, 100, 0, 5);
        step[0] = 32'd3478938;                  // 2^32 / 1234.567
        signal(1, 0, 0, 0, 0, 5);
        settle;
        check(0, "triangle and noise", 125000, 4294967296.0 / 3478938.0, 40.0);
        check(1, "at the level, noise", 125000, 0.0, 0.0);
        // TRG_HYST below 12 keeps 12: the same noise still gives none
        hyst = 8'd2;
        settle;
        check(1, "hysteresis 2: 12", 125000, 0.0, 0.0);
        // and above, its own: a square from -25 to 25 never falls 30 below the level
        hyst = 8'd30;
        signal(1, 1, 1000, 25, 0, 0);
        settle;
        check(1, "hysteresis 30", 125000, 0.0, 0.0);
        hyst = 8'd12;
        settle;
        check(1, "hysteresis 12", 125000, 1000.0, 0.0);
        // Each lane its own level: CH1 at 60 counts sees a square of 10 to 90; CH2 at -40 one of -90 to 10, not a
        // square of -25 to 25
        mcu.write(`R_FREQ_LEVEL, 16'hD83C);
        mcu.read(`R_FREQ_LEVEL, v);
        signal(0, 1, 500, 40, 50, 0);
        signal(1, 1, 1000, 25, 0, 0);
        settle;
        if (v !== 16'hD83C) begin
            $display("FAIL freq: FREQ_LEVEL reads %h", v);
            errors = errors + 1;
        end
        check(0, "level 60", 125000, 500.0, 0.0);
        check(1, "level -40, above it", 125000, 0.0, 0.0);
        signal(1, 1, 1000, 50, -40, 0);
        signal(0, 1, 500, 25, 0, 0);
        settle;
        check(1, "level -40", 125000, 1000.0, 0.0);
        check(0, "level 60, below it", 125000, 0.0, 0.0);
        mcu.write(`R_FREQ_LEVEL, 16'd0);
        // gates of 2 ms, and 0 counting as 1
        mcu.write(`R_FREQ_GATE, 16'd2);
        mcu.read(`R_FREQ_GATE, v);
        signal(0, 1, 250, 100, 0, 0);
        signal(1, 2, 0, 40, 0, 0);
        step[1] = 32'd5522532;                  // 777.7 clocks
        settle;
        check(0, "500 kHz, 2 ms", 250000, 250.0, 0.0);
        check(1, "triangle, 2 ms", 250000, 4294967296.0 / 5522532.0, 2.0);
        if (v !== 16'd2) begin
            $display("FAIL freq: FREQ_GATE reads %0d", v);
            errors = errors + 1;
        end
        mcu.write(`R_FREQ_GATE, 16'd0);
        signal(1, 0, 0, 0, -128, 0);
        settle;
        check(0, "500 kHz, gate 0", 125000, 250.0, 0.0);
        check(1, "at the bottom", 125000, 0.0, 0.0);
        counter(0, s_a_before, e_got, c_got);
        counter(1, s_b_before, e_got, c_got);
        if (s_a_before !== s_b_before) begin
            $display("FAIL freq: the counters' SEQ differ: %0d, %0d", s_a_before, s_b_before);
            errors = errors + 1;
        end
        #5000000;
        counter(0, s_got, e_got, c_got);
        if (s_got - s_a_before < 16'd4 || s_got - s_a_before > 16'd6) begin
            $display("FAIL freq: SEQ moved by %0d in 5 ms of 1 ms gates", s_got - s_a_before);
            errors = errors + 1;
        end
        // A slow triangle with noise while the passes show a narrow range of it (two counts): the counter goes by
        // its own level, not the view's
        mcu.write(`R_FREQ_GATE, 16'd1);
        pass(1, 1, 16'h0300, 16'h0100, 16'h0300, 16'h0100, 1);
        pass(1, 1, 16'h0300, 16'h0100, 16'h0300, 16'h0100, 1);
        signal(0, 2, 0, 100, 0, 5);
        step[0] = 32'd3478938;
        settle;
        check(0, "narrow view, noise", 125000, 4294967296.0 / 3478938.0, 40.0);
        // A reset mid-gate, with about 250 edges counted: the first gate after it counts from the reset only, and
        // FREQ_LEVEL reads 0 again
        mcu.write(`R_FREQ_LEVEL, 16'h0505);
        signal(0, 1, 250, 100, 0, 0);
        mcu.write(`R_FREQ_GATE, 16'd2);
        settle;
        #1000000;
        @(posedge clk) #1 rst = 1;
        repeat (4) @(posedge clk);
        #1 rst = 0;
        mcu.write(`R_FREQ_GATE, 16'd1);
        s_got = 0;
        for (tries = 0; s_got == 0 && tries < 100; tries = tries + 1) begin
            #20000;
            counter(0, s_got, e_got, c_got);
        end
        // the gate starts at the reset, in any phase: 499 or 500 rises in it (stale counts would be 1000 edges)
        check(0, "first gate after a reset", 124900, 250.0, 0.0);
        mcu.read(`R_FREQ_LEVEL, v);
        if (v !== 16'd0) begin
            $display("FAIL freq: FREQ_LEVEL %h after a reset", v);
            errors = errors + 1;
        end
        if (errors == 0) $display("PASS freq");
        $finish;
    end
endmodule
