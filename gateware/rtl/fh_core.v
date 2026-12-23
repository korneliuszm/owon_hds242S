// The design without vendor primitives and pads, in one 125 MHz clock.
`include "fh_regs.vh"
module fh_core #(
    parameter [15:0] VERSION = 16'h0001,
    parameter [31:0] BUILD = 32'h0,
    parameter        PANEL_RESET = 1'b1     // fh_board.vh
) (
    input             clk,
    input             rst,
    input             pll_lock,
    input      [7:0]  bus_a,
    input      [15:0] bus_d,
    input             bus_ne,
    input             bus_noe,
    input             bus_nwe,
    output     [15:0] bus_q,
    output            bus_oe,
    output            restart,
    output            reboot,
    output     [7:0]  reboot_addr,
    input      [7:0]  adc_a_rise,   // the ADC's bytes, as the rising and the falling edge took them
    input      [7:0]  adc_a_fall,
    input      [7:0]  adc_b_rise,
    input      [7:0]  adc_b_fall,
    output            adc_clk_on,
    output            adc_clk_late,
    output     [1:0]  adc_route,
    output            adc_step,
    output            adc_earlier,
    input             adc_step_done,
    input             alive,        // the PLL's lock itself, for what must be safe without a clock
    output reg        live,         // out of reset and clocked: the display's outputs may move
    output     [1:0]  fe_att,
    output     [5:0]  fe_gain,
    output     [1:0]  fe_dc,
    output     [1:0]  fe_bwl,
    output     [1:0]  fe_pos,
    output     [13:0] dac,
    output            gen_off,
    output            gen_range,
    output            gen_offset,
    output            lcd_reset,
    output            lcd_cs,
    output            lcd_scl,
    output            lcd_sda,
    output            backlight,
    output            buzzer,
    output            probe_comp,
    output     [1:0]  meter,        // T13, T14: stock's meter lines, open as stock's (meter_out.v)
    // pixel stream to the panel driver
    input             px_start,
    output            px_valid,
    input             px_ready,
    output     [15:0] px_rgb,       // hole and layer not yet applied
    output            px_hole,      // nothing of the MCU's layer here
    output            px_first,
    output            px_last,
    input      [8:0]  px_x,         // the panel's next pixel
    input      [7:0]  px_y,
    output     [15:0] px_below      // what shows through the hole: the traces and graticule
);
    wire        wr, rd_end, rd_busy, unlocked;
    wire [7:0]  wa, ra;
    wire [15:0] wd, rd_sys, rd_pal, rd_adc, rd_acq, rd_rec, rd_fe, rd_vrt, rd_panel, rd_board, rd_phase, rd_trc;
    wire [15:0] rd_shot, rd_gen, rd_meas, rd_meter;
    wire [4:1]  open;
    reg  [15:0] rd;

    // Three clocks from address to answer: two for a block's RAM and its output register, one to merge the blocks
    bus_slave #(.RD_LATENCY(3), .LONG(`R_RD_DATA)) bus (
        .clk(clk), .rst(rst), .pin_a(bus_a), .pin_d(bus_d), .pin_ne(bus_ne), .pin_noe(bus_noe), .pin_nwe(bus_nwe),
        .pin_q(bus_q), .pin_oe(bus_oe), .wr(wr), .wr_addr(wa), .wr_data(wd), .rd_addr(ra), .rd_data(rd),
        .rd_end(rd_end), .rd_busy(rd_busy));

    sys_regs #(.VERSION(VERSION), .BUILD(BUILD)) sys (
        .clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd(rd_sys), .pll_lock(pll_lock),
        .unlocked(unlocked), .open(open),
        .restart(restart), .reboot(reboot), .reboot_addr(reboot_addr));

    wire        f_we, f_re, f_gate;
    wire [14:0] f_wa, f_ra, f_fetch, f_at;
    wire [15:0] f_wd, f_rd, f_back, f_word, p_rgb;
    wire [3:0]  p_val;
    wire        hole;
    frame_port port (.clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(rd_end), .busy(f_re),
                     .we(f_we), .addr(f_wa), .wdata(f_wd), .gate(f_gate), .fetch(f_fetch), .rdata(f_back), .at(f_at), .word(f_word));
    wire        s_on;                   // the screen read-back has the store's MCU port, and holds the traces
    wire [14:0] s_fa;
    wire [8:0]  s_x;
    wire [7:0]  s_y;
    wire [3:0]  s_val;
    wire [15:0] s_rgb, s_below;
    frame_store store (.clk(clk), .a_we(f_we && !s_on), .a_addr(f_wa), .a_wdata(f_wd), .a_raddr(s_on ? s_fa : f_fetch),
                       .a_rdata(f_back), .a_at(f_at), .re(f_re), .raddr(f_ra), .rdata(f_rd));
    wire [15:0] c_ch1, c_ch2, c_dot, c_edge, c_ref;
    palette pal (.clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd(rd_pal), .value(p_val), .rgb(p_rgb),
                 .value2(s_val), .rgb2(s_rgb), .c_ch1(c_ch1), .c_ch2(c_ch2), .c_dot(c_dot), .c_edge(c_edge),
                 .c_ref(c_ref));
    frame_reader reader (
        .clk(clk), .rst(rst), .start(px_start), .re(f_re), .raddr(f_ra), .rdata(f_rd), .value(p_val),
        .value_rgb(p_rgb), .valid(px_valid), .ready(px_ready), .rgb(px_rgb), .hole(hole), .first(px_first),
        .last(px_last));

    // The display's group needs no unlocking: Owon's bootloader and our loader draw without knowing a lock
    wire [1:0] layers;
    initial live = 1'b0;
    always @(posedge clk or negedge alive)
        if (!alive) live <= 1'b0;
        else live <= !rst;
    panel_port #(.RESET(PANEL_RESET)) setup (.clk(clk), .rst(rst), .live(live), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd(rd_panel),
                      .layers(layers),
                      .pin_reset(lcd_reset), .pin_cs(lcd_cs), .pin_scl(lcd_scl), .pin_sda(lcd_sda));
    wire trg_out, t_pulse, g_cycle, by_phase;       // the capture's triggers, trigger out's pulse, the generator's cycle
    board_out board (.clk(clk), .rst(rst), .live(live), .wr(wr), .unlocked(unlocked), .trg(trg_out), .cycle(g_cycle),
                     .by_phase(by_phase), .pulse(t_pulse), .wa(wa), .wd(wd), .ra(ra), .rd(rd_board),
                     .pin_light(backlight),
                     .pin_buzzer(buzzer), .pin_comp(probe_comp));
    // Stock's meaning at stock's index, unlocked: meter.c writes it under either gateware, and no current path is here
    meter_out meter_lines (.clk(clk), .alive(alive), .wr(wr), .wa(wa), .wd(wd[1:0]), .ra(ra), .rd(rd_meter),
                           .pin_func(meter[1]), .pin_wave(meter[0]));
    assign px_hole = hole || !layers[0];
    shot snap (.clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(rd_end), .rd(rd_shot), .on(s_on),
               .mcu_on(layers[0]), .f_addr(s_fa), .f_rdata(f_back), .value(s_val), .rgb(s_rgb), .sx(s_x),
               .sy(s_y), .below(s_below));

    always @(posedge clk)
        rd <= rd_trc | rd_sys | rd_pal | rd_adc | rd_acq | rd_rec | rd_fe | rd_vrt | rd_panel | rd_board | rd_phase |
              rd_shot | rd_gen | rd_meas | rd_meter |
              (ra == `R_LCD_DATA ? f_word : ra == `R_LCD_WRITE ? {f_gate, f_wa} : 16'd0);

    // What drives a relay, a DAC, the generator or any other part takes its writes from here, not from wr
    wire wr_hw = wr && unlocked;

    wire signed [7:0] s_a, s_b;
    adc_port adc (.clk(clk), .rst(rst), .alive(alive), .open(open[1]), .wr(wr), .wr_hw(wr_hw), .wa(wa), .wd(wd[6:0]),
                  .ra(ra), .pin_route(adc_route),
                  .rd(rd_adc),
                  .a_rise(adc_a_rise), .a_fall(adc_a_fall), .b_rise(adc_b_rise), .b_fall(adc_b_fall),
                  .clk_on(adc_clk_on), .clk_late(adc_clk_late), .s_a(s_a), .s_b(s_b));

    adc_phase phase (.clk(clk), .rst(rst), .open(open[1]), .wr(wr_hw), .wa(wa), .wd(wd[5:0]), .ra(ra),
                     .rd(rd_phase), .step(adc_step),
                     .earlier(adc_earlier), .step_done(adc_step_done));

    wire [1:0] gnd;
    front_end front (.clk(clk), .rst(rst), .alive(alive), .open(open[2]), .open_att(open[3]), .wr(wr_hw), .wa(wa),
                     .wd(wd),
                     .ra(ra), .rd(rd_fe), .pin_att(fe_att), .pin_gain(fe_gain), .pin_dc(fe_dc), .pin_bwl(fe_bwl),
                     .pin_pos(fe_pos), .gnd(gnd));
    gen dds (.clk(clk), .rst(rst), .alive(alive), .open(open[4]), .wr(wr_hw), .wa(wa), .wd(wd), .ra(ra),
             .rd_end(rd_end), .pulse(t_pulse), .by_phase(by_phase), .cycle(g_cycle), .rd(rd_gen), .pin_dac(dac), .pin_off(gen_off), .pin_range(gen_range),
             .pin_offset(gen_offset));

    wire signed [7:0] v_a, v_b;
    vertical scale (.clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd(rd_vrt), .gnd(gnd), .in_a(s_a),
                    .in_b(s_b),
                    .out_a(v_a), .out_b(v_b));

    wire        m_we;
    wire [14:0] m_wa, m_ra, m_first;
    wire [15:0] m_wd, m_rd;
    wire        d_req, d_gnt, d_val, r_one, r_hires, r_src;   // the drawer's side of the port; the record's format
    wire        r_ok, r_peak, r_wrap;        // the record shown: there is one; a ring run through
    wire signed [10:0] r_place;         // the shown record's trigger, once r_placed
    wire        r_placed, r_more;       // and captures go on after it
    wire [8:0]  r_unit;                 // and a count in its points, for the measurements
    wire        r_new, w_begin, p_busy; // a record in; a capture writing; a pass
    wire [14:0] r_mask, r_base, w_mask, w_base, p_mask, p_base;     // the regions of each
    wire [15:0] r_len;
    wire [7:0]  t_hyst;
    wire [14:0] d_addr;
    wire        v_req, v_gnt, v_val;    // averaging's side of the port
    wire [14:0] v_addr;
    acquire acq (.clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(rd_end), .rd_busy(rd_busy),
                 .gen_cycle(g_cycle), .trg_out(trg_out), .p_busy(p_busy), .p_mask(p_mask), .p_base(p_base), .rd(rd_acq), .s_a(v_a), .s_b(v_b), .we(m_we),
                 .waddr(m_wa), .wdata(m_wd), .first(m_first),
                 .rec_ok(r_ok), .rec_mask(r_mask), .rec_base(r_base), .rec_one(r_one), .rec_hires(r_hires),
                 .rec_src(r_src), .rec_peak(r_peak), .rec_unit(r_unit), .hyst_now(t_hyst), .rec_len(r_len),
                 .rec_new(r_new), .rec_wrap(r_wrap), .w_begin(w_begin), .w_mask(w_mask), .w_base(w_base),
                 .rec_place(r_place),
                 .rec_placed(r_placed), .more_to_come(r_more), .v_req(v_req), .v_addr(v_addr), .v_gnt(v_gnt), .v_val(v_val), .rdata(m_rd));
    record_mem record (.clk(clk), .we(m_we), .waddr(m_wa), .wdata(m_wd), .raddr(m_ra), .rdata(m_rd));
    wire        o_req, o_gnt, o_val, o_raw;
    wire [14:0] o_addr;
    readout out (.clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(rd_end), .rd(rd_rec),
                 .first(m_first), .raw(o_raw), .req(o_req), .addr(o_addr), .gnt(o_gnt), .val(o_val), .rdata(m_rd));
    record_port port_r (.clk(clk), .a_req(o_req), .a_addr(o_addr), .a_gnt(o_gnt), .a_val(o_val),
                        .b_req(d_req), .b_addr(d_addr), .b_gnt(d_gnt), .b_val(d_val),
                        .a_mask(r_mask | {15{o_raw}}), .a_base(r_base & ~{15{o_raw}}), .b_mask(p_mask), .b_base(p_base),
                        .c_req(v_req), .c_addr(v_addr), .c_gnt(v_gnt), .c_val(v_val), .raddr(m_ra));
    wire        m_go, m_take, m_ea, m_eb, m_over, m_join, m_done;
    wire [15:0] m_al, m_ah, m_bl, m_bh;
    traces trc (.clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(rd_end), .rd(rd_trc),
                .frame(px_start), .x(px_x), .y(px_y), .sx(s_x), .sy(s_y), .s_below(s_below), .hold(s_on),
                .on(layers[1]), .c_ch1(c_ch1),
                .c_ch2(c_ch2), .c_dot(c_dot), .c_edge(c_edge), .c_ref(c_ref), .first(m_first),
                .shown(r_ok), .r_mask(r_mask), .r_base(r_base), .rec_new(r_new), .rec_place(r_place),
                .rec_placed(r_placed), .more(r_more), .w_begin(w_begin), .w_mask(w_mask),
                .w_base(w_base), .p_busy(p_busy), .p_mask(p_mask), .p_base(p_base), .len(r_len), .wrap(r_wrap),
                .one(r_one), .hires(r_hires), .peak(r_peak), .src(r_src), .req(d_req), .addr(d_addr), .gnt(d_gnt),
                .val(d_val), .rdata(m_rd), .below(px_below), .m_go(m_go), .m_take(m_take), .m_ea(m_ea), .m_eb(m_eb),
                .m_al(m_al), .m_ah(m_ah), .m_bl(m_bl), .m_bh(m_bh), .m_over(m_over), .m_join(m_join), .m_done(m_done));
    meas mz (.clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(rd_end), .rd(rd_meas), .go(m_go),
             .unit(r_unit),
             .take(m_take), .ea(m_ea), .eb(m_eb), .al(m_al), .ah(m_ah), .bl(m_bl), .bh(m_bh), .over(m_over),
             .with_prev(m_join), .done(m_done),
             .hyst(t_hyst), .s_a(v_a), .s_b(v_b));
endmodule
