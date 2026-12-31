// Register indexes of the FreeHDS gateware. Index i is at 0x60000000 + (i << 17) on the MCU's bus, 16 bits wide.
// Fields and the reserved ranges: docs/gateware-registers.md; change both together.
`ifndef FH_REGS_VH
`define FH_REGS_VH

// High resolution's filters (docs/gateware-cic.md): 3 the plain sum and CIC2. Trial forms, by run.py's and gw_build.py's
// --orders: 1 the sum alone, 5 CIC3 in CIC2's place, 7 all
`ifndef FH_HIRES_ORDERS
`define FH_HIRES_ORDERS 3'd3
`endif

// Serial triggers (docs/gateware-i2c.md): 2 UART and I2C. Trial forms, by --i2c: 1 without the data byte before,
// 0 UART alone (FH_NO_I2C, as the ports for I2C's lines go too)
`ifdef FH_NO_I2C
`define FH_I2C 2'd0
`else
`define FH_I2C_LINES
`ifndef FH_I2C
`define FH_I2C 2'd2
`endif
`endif

// System
`define R_ID0         8'h00
`define R_ID1         8'h04
`define R_VERSION     8'h05
`define R_BUILD0      8'h06
`define R_BUILD1      8'h07
`define R_STATUS      8'h08
`define R_SCRATCH     8'h09
`define R_REBOOT_ADDR 8'h0A
`define R_REBOOT_KEY  8'h0B
`define R_UNLOCK      8'h0C
`define R_OPEN        8'h0D
`define R_RESET_KEY   8'h0E   // FH_RESET_KEY puts our reset on, as a lost lock does; taken only while unlocked
`define R_FEATURES    8'h0F   // FH_FEATURES, read only

// At stock's indexes, with stock's meaning: Owon's bootloader and FreeHDS's resident loader use them on any gateware
`define R_LCD_DATA    8'h01
`define R_LCD_WRITE   8'h02
`define R_LAYERS      8'h03
`define R_READY       8'h49
`define R_SHOT_LOAD   8'hA0   // the screen read back, as stock's: 1 starts at SHOT_ADDR, pixels made as read
`define R_SHOT_ADDR0  8'hA1   // the band's first pixel (0 the top left), low half
`define R_SHOT_ADDR1  8'hA2
`define R_SHOT_DATA   8'hA3   // the band's next pixel, RGB565 as the panel shows it
`define R_SHOT_READY  8'hA4
`define R_SHOT_ON     8'hA5
`define R_METER       8'hAA   // bit 0 lets the 54 kHz onto T13 (*likely* U15's power); bit 1 on T14, the function line
`define R_BUZZER      8'hAB
`define R_BACKLIGHT   8'hAD
`define R_PALETTE     8'hC0  // C0-CC: pixel values 3-15
`define R_PALETTE_DOTS 8'hCD // the graticule's dots and centre axes
`define R_TRACE_CTRL  8'hD0   // a write applies D1-D8 and DD at the next pass
`define R_TRACE_START0 8'hD1  // the view: START, 1/256 point, low half
`define R_TRACE_STEP  8'hD2
`define R_TRACE_START1 8'hD3
`define R_TRACE_GAIN_A 8'hD4
`define R_TRACE_GAIN_B 8'hD5
`define R_TRACE_POS_A 8'hD6
`define R_TRACE_POS_B 8'hD7
`define R_TRACE_STEP_FINE 8'hD8   // the step's 8 bits below TRACE_STEP's
`define R_REF_SHOW    8'hD9   // bits 1:0: the two reference slots shown
`define R_REF_IDX     8'hDA   // bits 8:0 the column, bit 9 the slot: where REF_DATA writes next
`define R_REF_DATA    8'hDB   // {top row, bottom row} of that column; then the next column
`define R_TRACE_PERSIST 8'hDC // bit 0: keep each column's highest and lowest row; bit 1: forget them
`define R_TRACE_INTERP 8'hDD  // bit 0: the sin(x)/x curve instead of lines; bit 1: a pen of one pixel, not three
`define R_PANEL_RESET 8'hF8
`define R_PANEL_SETUP 8'hFC

// The capture: settings are taken over at ACQ_CMD's start
`define R_ACQ_CMD     8'h10
`define R_ACQ_MODE    8'h11
`define R_ACQ_DIV0    8'h12
`define R_ACQ_DIV1    8'h13
`define R_ACQ_PRE     8'h14
`define R_ACQ_POST    8'h15
`define R_ACQ_WAIT0   8'h16
`define R_ACQ_WAIT1   8'h17
`define R_ACQ_SHIFT   8'h18
`define R_ACQ_RECORDS 8'h19   // records completed, 16 bits, wrapping
`define R_ACQ_STATUS  8'h1A
`define R_ACQ_FRAC    8'h1B
`define R_ACQ_SUB0    8'h1C
`define R_ACQ_SUB1    8'h1D
`define R_ACQ_COUNT0  8'h1E
`define R_ACQ_COUNT1  8'h1F
`define R_ACQ_DELAY0  8'h20   // words from the trigger's on before POST counts, 24 bits
`define R_ACQ_DELAY1  8'h21
`define R_ACQ_PLACE   8'h22   // the shown record's trigger: bits 10:0 its place in 1/256 point, bit 15 a real one
`define R_SEG_SETUP   8'h23   // bits 7:0 N, 10:8 the slot's words: 128 << k; bit 11 a ring until a stop, else N and done
`define R_SEG_DONE    8'h24   // bits 7:0 segments held, 15:8 the newest one's slot; a read holds SEG_COUNT
`define R_SEG_FIRST   8'h25   // for the next SEG_SHOW: its entry's word 0
`define R_SEG_PLACE   8'h26   // and its trigger's place, as ACQ_PLACE
`define R_SEG_SHOW    8'h27   // the slot shown from now on; taken only with no run going
`define R_AVG_SHIFT   8'h28   // bits 2:0 log2 N, 1 to 5; bit 8 stop with N in
`define R_AVG_COUNT   8'h29   // captures in the average
`define R_SEG_COUNT0  8'h2A   // segments completed since the start, at the last read of SEG_DONE
`define R_SEG_COUNT1  8'h2B
`define R_TRG_MODE    8'h30
`define R_TRG_LEVEL   8'h31
`define R_TRG_HYST    8'h32
`define R_TRG_LEVEL2  8'h33
`define R_TRG_COND    8'h34
`define R_TRG_T1_0    8'h35
`define R_TRG_T1_1    8'h36
`define R_TRG_T2_0    8'h37
`define R_TRG_T2_1    8'h38
`define R_TRG_HOLD0   8'h39
`define R_TRG_HOLD1   8'h3A
`define R_TRG_COUNT   8'h3B
`define R_RD_POS      8'h70
`define R_RD_DATA     8'h71

// The ADC
`define R_TRIG_OUT    8'h3C   // the compensation terminal: bits 1:0 1 kHz, the trigger's pulse, the generator's cycle
`define R_TRIG_OUT_WIDTH 8'h3D // the pulse, in clocks
`define R_TRG_GEN_DELAY 8'h3E  // the generator's cycle to the trigger, in clocks
`define R_TRG_SERIAL  8'h3F   // serial triggers: the value, the type, the frame; its write starts the receiver afresh
`define R_ADC_CLOCK   8'h50     // on, late, the edges, the routing balls, A a clock later
`define R_ADC_DATA    8'h51
`define R_ADC_LIVE    8'h52
`define R_ADC_PHASE   8'h53

// The front end's lines, and the samples' offset, clip and gain
`define R_FE_ATT      8'h60
`define R_FE_LINES    8'h61
`define R_FE_POS1     8'h62
`define R_FE_POS2     8'h63
`define R_VRT_TRIM_A  8'h64
`define R_VRT_TRIM_B  8'h65
`define R_VRT_OFFSET  8'h66
`define R_VRT_CLIP    8'h67
`define R_VRT_POS     8'h68

// The generator, at stock's indexes with stock's meaning (src/gen.c), but GEN_DUTY and engine 4
`define R_GEN_RANGE   8'h54   // PWM of 12,500 clocks
`define R_GEN_OFFSET  8'h56   // PWM of 12,500 clocks
`define R_GEN_ZERO    8'h57   // ours: 56's code for 0 V, which the shut group holds; only configuration resets it
`define R_GEN_AMP     8'h5B   // the samples' factor, 65536 for one
`define R_GEN_STEP0   8'h80   // 80-82: phase step, taken with 82
`define R_GEN_STEP1   8'h81
`define R_GEN_STEP2   8'h82
`define R_GEN_TABLE_RST 8'h83 // a write starts the table over; reads the position
`define R_GEN_TABLE   8'h84
`define R_GEN_HIGH0   8'h85   // 85-87: square, clocks held high less 1, taken with 87
`define R_GEN_HIGH1   8'h86
`define R_GEN_HIGH2   8'h87
`define R_GEN_LOW0    8'h88   // 88-8A: and low, taken with 8A
`define R_GEN_LOW1    8'h89
`define R_GEN_LOW2    8'h8A
`define R_GEN_ENGINE  8'h8B
`define R_GEN_DUTY    8'h8F   // ours: engine 4's share of the period high
`define R_GEN_ON      8'h90
`define R_GEN_OFF     8'hB8

// Measurements of each shown trace pass, the counters, the 600 screen points
`define R_MEAS_SEQ    8'h91   // counts the published sets
`define R_MEAS_IDX    8'h92   // the word MEAS_DATA gives next
`define R_MEAS_DATA   8'h93   // that word; then the index moves on
`define R_POINTS_IDX  8'h94   // bits 8:0 the column, bit 9 the channel
`define R_POINTS_DATA 8'h95   // {highest, lowest} top byte; then the next column
`define R_FREQ_GATE   8'h96   // the counters' gate in ms, 0 counting as 1
`define R_FREQ_LEVEL  8'h97   // the counters' levels, signed counts: CH1's (lane A) in 7:0, lane B's in 15:8

`define FH_REBOOT_KEY 16'hB007
`define FH_RESET_KEY  16'hFA17
// What this image has beyond the first ones of VERSION 1, which read 0 here: bit 0 GEN_ZERO, held while the generator's
// group is shut; bit 1 RESET_KEY; bit 2 REPEAT, LIVE, ACQ_RECORDS and ACQ_PLACE; bit 3 FMAX and FMIN among
// the measurements; bit 4 TRACE_PERSIST; bit 5 the segments; bit 6 a
// frame's last capture bright, its others dim; bit 7 averaging;
// bit 8 trigger out, the generator as the trigger's source; bit 9 TRACE_INTERP; bit 10 serial
// triggers, UART; bit 11 TRACE_INTERP's thin pen; bit 13 I2C; bit 14 CIC2 (12 is the HDS2202S's image, on
// its branch). The firmware logs what it misses (src/scope_hw_fh.c)
`define FH_FEATURES   (16'h0FFF | (`FH_I2C != 0 ? 16'h2000 : 16'h0000) | ((`FH_HIRES_ORDERS & 2) != 0 ? 16'h4000 : 16'h0000))
`define FH_UNLOCK_HIGH 8'h5A  // the unlock key's high byte; the low one is the map's version

// What the generator's shut group holds from configuration on, until the MCU gives the unit's own: 56's code for 0 V
// (stock's on an HDS25S; stage 7 gives the HDS242S's) and 54 at 1 Vpp. src/gen.c has the same two (FB_OFFSET, FB_RANGE)
`define FH_GEN_ZERO   16'h1B0B
`define FH_GEN_RANGE  16'h0A8C

`endif
