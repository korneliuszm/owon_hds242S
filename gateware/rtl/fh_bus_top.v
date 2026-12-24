// Stage 2's image (docs/gateware-bench.md): the 10 MHz clock, the PLL, the MCU's bus and the ADC's data balls, all
// inputs but the bus's 16 data balls, which drive only while NE and NOE are low. Stock's outputs are inputs here.
`include "build_id.vh"
module fh_bus_top (
    input         clk_10m,
    input  [7:0]  bus_a,
    inout  [15:0] bus_d,
    input         bus_ne,
    input         bus_noe,
    input         bus_nwe,
    input  [7:0]  adc_a,
    input  [7:0]  adc_b,
    // fh_top's outputs, read by nothing: each gets the weak pull of the level stock gives it (tools/gw_build.py)
    input         adc_clk_a,
    input         adc_clk_b,
    input  [1:0]  adc_route,
    input  [1:0]  fe_att,
    input  [5:0]  fe_gain,
    input  [1:0]  fe_dc,
    input  [1:0]  fe_bwl,
    input  [1:0]  fe_pos,
    input  [13:0] dac_d,
    input         dac_clk,
    input         gen_off,
    input         gen_range,
    input         gen_offset,
    input         lcd_clk,
    input         lcd_hsync,
    input         lcd_vsync,
    input         lcd_de,
    input  [15:0] lcd_rgb,
    input         lcd_reset,
    input         lcd_cs,
    input         lcd_scl,
    input         lcd_sda,
    input         backlight,
    input         buzzer,
    input         probe_comp,
    input  [1:0]  meter         // T13, T14: stock's meter lines
);
    wire clk, clk_adc, lock, step_done;
    pll_125 pll (.clk_10m(clk_10m), .clk_125m(clk), .clk_adc(clk_adc), .lock(lock), .step(1'b0), .earlier(1'b0),
                 .step_done(step_done));

    // Reset as fh_top's: until the PLL has been locked for 0.5 ms, and again whenever it loses lock
    reg [1:0] lock_s;
    reg [16:0] up;
    initial begin
        lock_s = 2'b00;
        up = 17'd0;
    end
    wire      rst = !up[16];
    wire      restart;                       // the MCU's RESET_KEY
    always @(posedge clk) begin
        lock_s <= {lock_s[0], lock};
        if (!lock_s[1] || restart) up <= 17'd0;
        else if (rst) up <= up + 17'd1;
    end

    wire [15:0] q;
    wire        oe;
    assign bus_d = oe ? q : 16'hzzzz;

    wire [7:0] a_rise, a_fall, b_rise, b_fall;
    ddr_in adc_da (.clk(clk), .pin(adc_a), .rise(a_rise), .fall(a_fall));
    ddr_in adc_db (.clk(clk), .pin(adc_b), .rise(b_rise), .fall(b_fall));

    wire       reboot;
    wire [7:0] reboot_addr;
    fh_bus_core #(.BUILD(`FH_BUILD_ID)) core (
        .clk(clk), .rst(rst), .pll_lock(lock_s[1]), .bus_a(bus_a), .bus_d(bus_d), .bus_ne(bus_ne),
        .bus_noe(bus_noe), .bus_nwe(bus_nwe), .bus_q(q), .bus_oe(oe), .restart(restart),
        .reboot(reboot), .reboot_addr(reboot_addr),
        .adc_a_rise(a_rise), .adc_a_fall(a_fall), .adc_b_rise(b_rise), .adc_b_fall(b_fall));

    fpga_reboot reload (.clk(clk), .rst(rst), .request(reboot), .flash_addr(reboot_addr));
    wire unused = &{1'b0, clk_adc, step_done, adc_clk_a, adc_clk_b, adc_route, fe_att, fe_gain, fe_dc, fe_bwl, fe_pos,
                    dac_d, dac_clk, gen_off, gen_range, gen_offset, lcd_clk, lcd_hsync, lcd_vsync, lcd_de, lcd_rgb,
                    lcd_reset, lcd_cs, lcd_scl, lcd_sda, backlight, buzzer, probe_comp, meter};
endmodule
