// Pads and clock of the mapping gateware. It uses the chip's own oscillator (203 to 377 MHz), which may only feed a PLL:
// the board's clock is not known to arrive. Loop filter: what TD's wizard gives from 12 MHz at the detector, times 36
// (docs/gateware-design.md "PLL settings"). FIN is the fastest oscillator, as in timing.sdc; it sets nothing.
module pinmap_top #(parameter N = 181) (
    inout  [26:0]   bus,
    input  [N-28:0] other,
    input           held    // a ball stock drives that the map leaves out (M14, DOUT): read by nothing, only its pull
);
    wire       osc, clk, lock, ps;
    wire [4:0] c;
    (* dont_touch = "true" *) EG_PHY_OSC #(.STDBY("DISABLE")) oscillator (.osc_dis(1'b0), .osc_clk(osc));
    EG_LOGIC_BUFG buf_clk (.i(c[0]), .o(clk));
    EG_PHY_PLL #(                   // detector at 1/16 (13 to 24 MHz), VCO at twice, output at 1/4 of the oscillator
        .FIN("377.358"), .REFCLK_DIV(16), .FBCLK_DIV(32),
        .FEEDBK_MODE("NOCOMP"), .FEEDBK_PATH("VCO_PHASE_0"),
        .CLKC0_ENABLE("ENABLE"), .CLKC0_DIV(8), .CLKC0_CPHASE(7), .CLKC0_FPHASE(0),
        .STDBY_ENABLE("DISABLE"), .PLLRST_ENA("ENABLE"), .SYNC_ENABLE("DISABLE"),
        .GMC_GAIN(0), .ICP_CURRENT(9), .KVCO(2), .LPF_CAPACITOR(2), .LPF_RESISTOR(8)
    ) pll (
        .refclk(osc), .fbclk(1'b0), .reset(1'b0), .stdby(1'b0), .extlock(lock), .clkc(c), .load_reg(1'b0),
        .psclk(1'b0), .psdown(1'b0), .psstep(1'b0), .psclksel(3'b000), .psdone(ps),
        .dclk(1'b0), .dcs(1'b0), .dwe(1'b0), .di(8'h00), .daddr(6'h00));

    wire [26:0] drv, oe;
    wire        reload;
    wire [7:0]  reload_from;
    pinmap_core #(.N(N)) core (.clk(clk), .ready(lock), .pin({other, bus}), .drv(drv), .oe(oe),
                               .reload(reload), .reload_from(reload_from));
    fpga_reboot reboot (.clk(clk), .rst(1'b0), .request(reload), .flash_addr(reload_from));
    genvar g;
    generate
        for (g = 0; g < 27; g = g + 1) begin : pad
            assign bus[g] = oe[g] ? drv[g] : 1'bz;
        end
    endgenerate
    wire unused = &{1'b0, held};
endmodule
