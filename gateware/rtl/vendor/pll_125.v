// 10 MHz to 125 MHz. VCO 1000 MHz (DS300: 300-1200), fed back inside the PLL (its phase against the input is of no
// interest here), so the phase detector runs at 10 MHz, the least DS300 allows. Loop filter: what TD's wizard gives for
// the same case (10 MHz at the detector, times 100; docs/gateware-design.md "PLL settings").
// Output 1 is the ADC's clock: each step moves it by one of the VCO's eight phases, 125 ps, without end either way.
module pll_125 (
    input  clk_10m,
    output clk_125m,
    output clk_adc,
    output lock,
    input  step,                    // a rising edge, on clk_125m, moves the ADC's clock
    input  earlier,                 // which way
    output step_done
);
    wire [4:0] c;
    EG_LOGIC_BUFG buf_clk (.i(c[0]), .o(clk_125m));
    EG_LOGIC_BUFG buf_adc (.i(c[1]), .o(clk_adc));
    EG_PHY_PLL #(
        .FIN("10.000"), .REFCLK_DIV(1), .FBCLK_DIV(100),
        .FEEDBK_MODE("NOCOMP"), .FEEDBK_PATH("VCO_PHASE_0"),
        .CLKC0_ENABLE("ENABLE"), .CLKC0_DIV(8), .CLKC0_CPHASE(7), .CLKC0_FPHASE(0),
        .CLKC1_ENABLE("ENABLE"), .CLKC1_DIV(8), .CLKC1_CPHASE(7), .CLKC1_FPHASE(0),
        .STDBY_ENABLE("DISABLE"), .PLLRST_ENA("ENABLE"), .SYNC_ENABLE("DISABLE"), .DPHASE_SOURCE("ENABLE"),
        .GMC_GAIN(0), .ICP_CURRENT(9), .KVCO(2), .LPF_CAPACITOR(2), .LPF_RESISTOR(8)
    ) pll (
        .refclk(clk_10m), .fbclk(1'b0), .reset(1'b0), .stdby(1'b0), .extlock(lock), .clkc(c), .load_reg(1'b0),
        .psclk(clk_125m), .psdown(earlier), .psstep(step), .psclksel(3'd1), .psdone(step_done),
        .dclk(1'b0), .dcs(1'b0), .dwe(1'b0), .di(8'h00), .daddr(6'h00));  // do, a SystemVerilog keyword, stays open
    wire unused = &{1'b0, c[4:2]};
endmodule
