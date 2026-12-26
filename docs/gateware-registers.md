# Gateware registers and bus timing

The register map of FreeHDS's own gateware (`gateware/`), as built so far: the bus, the system registers, the MCU's side
of the display, the ADC's port, the front end, the capture, the traces and the two reference slots, the measurements,
the frequency counters, the generator and the meter's lines. Simulated, placed and
routed; what has run on a scope is in [gateware-bench.md](gateware-bench.md)'s log. Stock's map is [re/fpga-registers.md](re/fpga-registers.md); the plan is in [gateware.md](gateware.md),
the structure in [gateware-design.md](gateware-design.md). The indexes are in `gateware/rtl/fh_regs.vh`: change both
together.

Index i is the 16-bit word at `0x60000000 + (i << 17)`, as with stock.

## Registers

Reset is what a register reads from configuration on, with no write: `tb_start` (`gateware/sim/start_model.py`) reads
every index and compares. Empty: no fixed value. A row of several indexes takes one value each ("0, `8000`"), the same
value in each ("each"), or one value split across them, low word first; "20 ms" counts clocks of 8 ns.

| Index | Name | Access | Reset | Meaning |
|---|---|---|---|---|
| `00` | ID0 | read | `4648` | "FH": tells our gateware from stock's |
| `01` | LCD_DATA | read, write | | Gate open: a write stores the frame's next word. Gate closed: a read gives the next word back. Words past the 19,200th are dropped; reads there mean nothing |
| `02` | LCD_WRITE | read, write | 0 | Write bit 0: 1 opens the gate, 0 closes it; either goes back to the frame's first word and ends the screen read-back (`A5`). Reads: bit 15 the gate, bits 14:0 the position in words |
| `03` | LAYERS | read, write | 1 | Bit 0: the MCU's frame is shown; black without it. Bit 1: the traces and graticule (below) |
| `04` | ID1 | read | `4453` | "DS" |
| `05` | VERSION | read | `0001` | Version of this map; `8001` (bit 15) is stage 2's bus-only image of it, which the scope backend leaves alone (the image ignores what `gen.c` and `lcd.c` still write) |
| `06`, `07` | BUILD | read | | Low and high half of the build: 28 bits of the git commit, then TD's place seed in bits 3-1 (`gw_build.py --seed`; 0 for most builds) and in bit 0 a 1 when `gateware/` had uncommitted changes |
| `08` | STATUS | read | | Bit 0: PLL locked. Bit 1: unlocked (`0C`). The rest reads 0 |
| `09` | SCRATCH | read, write | 0 | Holds what is written: a bus test |
| `0A` | REBOOT_ADDR | read, write | `000D` | Bits 23:16 of the flash address to reload from; `0D` is the golden image's place in the dual-boot plan |
| `0B` | REBOOT_KEY | write | | `B007` reloads the FPGA from that address (`rebootn` low for 8 us, the address set 16 clocks before); any other value does nothing. Reads 0 |
| `0C` | UNLOCK | read, write | 0 | Writing `5A01` unlocks what drives hardware, any other value locks it; the low byte is VERSION's. Reads 1 when unlocked |
| `0D` | OPEN | read, write (locked) | 0 | Opens the outputs group by group, after UNLOCK: bit 1 the ADC (shut, its clocks stop and its phase stays where it is), bit 2 the front end's lines, bit 3 the attenuators, bit 4 the generator (shutting it turns its output off and holds 0 V: GEN_ON 0, GEN_OFF 1, GEN_OFFSET GEN_ZERO's code). Locking closes all. The other groups of the plan come with their blocks |
| `0E` | RESET_KEY | write | | `FA17` puts our reset on for 0.5 ms, as a lost PLL lock does: READY 0, then every register at its start value (but METER and the two a row below names), and locked. The FPGA loads nothing again. Any other value does nothing. Taken only while unlocked. For testing the firmware's recovery (`:DEBug:GATEware:FAULt RESet`). Reads 0 |
| `0F` | FEATURES | read | `6FFF` | What this image has beyond the first ones of VERSION `0001`, which read 0 here. Bit 0: GEN_ZERO (`57`), held while the generator's group is shut. Bit 1: RESET_KEY (`0E`). Bit 2: captures that follow by themselves (ACQ_MODE bit 7, ACQ_RECORDS, ACQ_PLACE, TRACE_CTRL bit 7). Bit 3: FMAX and FMIN among the measurements. Bit 4: TRACE_PERSIST (`DC`). Bit 5: segments (ACQ_MODE bit 8, `23`-`2B`, RD_POS bit 15, TRACE_CTRL bit 8). Bit 6: two levels of brightness in a LIVE picture ([below](#two-levels-of-brightness)); no register goes with it. Bit 7: averaging (ACQ_MODE bit 9, `28`, `29`). Bit 8: [trigger out](#trigger-out-and-the-generator-as-source) (`3C`-`3E`, TRG_MODE bit 3, engine 5). Bit 9: TRACE_INTERP (`DD`). Bit 10: [serial triggers](#serial-triggers), UART (`3F`, trigger kind 7). Bit 11: TRACE_INTERP's thin pen (`DD` bit 1). Bit 12 is taken: the HDS2202S's image. Bit 13: [I2C](#serial-triggers-i2c) for the serial triggers. Bit 14: high resolution's second filter, CIC2 (ACQ_SHIFT bits 9:8). The firmware logs what it misses |
| `10` | ACQ_CMD | write | | Bit 0 starts a capture with the settings as they stand, also while one runs; bit 1 stops one; bit 2 triggers now, or as soon as the pre-trigger words are in |
| `11` | ACQ_MODE | read, write | 0 | Bits 1:0: 0 two channels, 1 one channel, 2 one channel interleaved (250 MS/s at DIV 1). Bit 2: peak detect. Bit 3: the channel for 1 (0 is A). Bit 4: auto, so WAIT counts. Bit 5: high resolution. Bit 6: roll. Bit 7: REPEAT, each complete record starts the next capture ("Captures that repeat" below). Bit 8: [segments](#segments). Bit 9: [averaging](#averaging) |
| `12`, `13` | ACQ_DIV | read, write | 1 | One sample every so many clocks of 8 ns, 24 bits |
| `14`, `15` | ACQ_PRE, ACQ_POST | read, write | 0, `8000` | Words before the trigger's, and from it on (1 or more). Together at most 32,768 |
| `16`, `17` | ACQ_WAIT | read, write | 20 ms | In auto: clocks from armed to a trigger of its own, 32 bits |
| `18` | ACQ_SHIFT | read, write | 0 | High resolution: the window's value is rounded and shifted right by bits 5:0 (0 to 63), then clipped to 16 bits. Bits 9:8, the filter: 0 the plain sum, all that firmware up to 0.25.0 uses; 1 CIC2 ([gateware-cic.md](gateware-cic.md)), for windows of 3 to 1,048,575 samples a channel and not interleaved; 2 and 3 are refused, as is a window CIC2 can't take. The other bits read 0 |
| `19` | ACQ_RECORDS | read | 0 | Counts the records completed, wrapping; roll's never complete. It moves as ACQ_PLACE takes that record's value |
| `1A` | ACQ_STATUS | read | | Bits 2:0: 0 idle, 1 starting (or waiting for a trace pass, below), 2 filling, 3 armed, 4 after the trigger (the delay included), 5 done. Bit 3: the record is ready. Bit 4: by a real trigger. Bit 5: the settings were refused, nothing started |
| `1B` | ACQ_FRAC | read | 0 | Where the signal passed the level: bits 7:0 how far before the trigger's sample, in 1/256 of the time between two samples (8 ns, interleaved 4). Bit 8: interleaved, that sample is lane B's, 4 ns after A's |
| `1C`, `1D` | ACQ_SUB | read | 0 | Clocks from the start of the trigger word's window to the trigger's sample (that word is number PRE - DELAY of the record, below: before it with a delay past PRE) |
| `1E`, `1F` | ACQ_COUNT | read | 0 | Words written since the start (a delay's included), 32 bits, wrapping. Read `1E` then `1F`: `1E` holds still while its own read is under way and passes its high half to `1F` as the read ends; `1F` alone gives the last such pair's (0 after a start). A start clears both |
| `20`, `21` | ACQ_DELAY | read, write | 0 | Trigger delay: words from the trigger's on that come before POST's, 24 bits (`21` bits 7:0). The ring is written all the while, so the record is the PRE + POST words that end DELAY + POST words from the trigger's, its first DELAY - PRE words after the trigger's word. Not used in roll; even with two words a window (below) |
| `22` | ACQ_PLACE | read | 0 | Of the last complete record, held through the next capture (SUB and FRAC are the capture's under way). Bits 10:0: its trigger's place past the start of the trigger word, signed, in 1/256 point: (256 SUB + 256 in lane B - FRAC) / the clocks a point takes, at every DIV (images without FEATURES bit 5: below 256). Bit 15: by a real trigger. Taken 14 clocks after the record completes; after a SEG_SHOW, SEG_PLACE |
| `23` | SEG_SETUP | read, write | 0 | [Segments](#segments): bits 7:0 N, bits 10:8 the slot's words, 128 << k; bit 11: 0 N segments and done, 1 a ring until a stop |
| `24` | SEG_DONE | read | 0 | Bits 7:0 the segments held, their entries included; bits 15:8 the newest one's slot. Both stand still during a read, and its end passes SEG_COUNT of the same moment to `2A`, `2B` |
| `25` | SEG_FIRST | write | 0 | For the next SEG_SHOW: word 0 of that slot's entry |
| `26` | SEG_PLACE | write | 0 | The same: its trigger's place, as ACQ_PLACE |
| `27` | SEG_SHOW | write | | The slot shown, drawn, measured and read by RD_POS from now on. Dropped unless the record shown is a segment and no capture runs (stopped, or N are in) |
| `28` | AVG_SHIFT | read, write | 0 | [Averaging](#averaging): bits 2:0 log2 N, 1 to 5; bit 8: stop with N captures in, for Single |
| `29` | AVG_COUNT | read | 0 | Captures in the average since the start, or since one without a trigger; stays at `FFFF` |
| `2A`, `2B` | SEG_COUNT | read | 0 | Segments completed since the start, 32 bits, as at the end of the last read of SEG_DONE |
| `30` | TRG_MODE | read, write | 0 | Bits 1:0: the direction, 0 rising, 1 falling, 2 or 3 either (for each kind below). Bit 2: the channel (interleaved: both lanes). Bit 3: the generator's cycle instead of a channel ([below](#trigger-out-and-the-generator-as-source)). Bits 6:4: the kind, below. Bits 12:8: 0 DC; 1 to 24 AC coupling, the mean taken over about 2^n clocks (25 to 31 act as 24). From a start the mean begins again, its step 1/2 and halving each time the samples since double: a capture that arms within a few periods of the start sees the trigger point move (a sine started at the worst phase, level at its middle: 4 % of a period after one period, 1 % after ten) |
| `31` | TRG_LEVEL | read, write | 0 | ADC counts, signed |
| `32` | TRG_HYST | read, write | 12 | Counts the signal must have been on the other side of a level since the start; 0 counts as 1. Past the ADC's range it never triggers. For both levels |
| `33` | TRG_LEVEL2 | read, write | 0 | The second level, for runt, window and slope: the upper level is the larger of the two |
| `34` | TRG_COND | read, write | 0 | For a width or a slope's time w: 0 w < T1, 1 w >= T1, 2 T1 <= w < T2, 3 w < T1 or w >= T2 |
| `35`, `36` | TRG_T1 | read, write | 0 | Samples of the trigger's signal (8 ns, interleaved 4), 32 bits. The Nth edge counts it from the start, as if a crossing had been seen at the last sample before the first window |
| `37`, `38` | TRG_T2 | read, write | 0 | The same |
| `39`, `3A` | TRG_HOLD | read, write | 0 | Holdoff: a trigger counts only this many samples after the last that counted (whether the capture took it or not); 0 off |
| `3B` | TRG_COUNT | read, write | 1 | N for the Nth edge; 0 counts as 1. With T1 0 every Nth crossing triggers, the count starting again after N |
| `3C` | TRIG_OUT | read, write (locked) | 0 | [Trigger out](#trigger-out-and-the-generator-as-source): the compensation terminal, bits 1:0: 0 or 3 1 kHz, 1 the trigger's pulse, 2 the generator's cycle, both at the terminal (E4 gives them inverted, below). Bit 2: both inverted, the pulse on Gen Out too. Bit 3: the cycle by the phase, for the source too. Written only while unlocked; a lock or a reset puts 0 back |
| `3D` | TRIG_OUT_WIDTH | read, write (locked) | 125 | The pulse, in clocks; 0 counts as 1. Put back as `3C` |
| `3E` | TRG_GEN_DELAY | read, write | 0 | Bits 5:0: the generator's cycle reaches the trigger so many clocks later |
| `3F` | TRG_SERIAL | read, write | 0 | [Serial triggers](#serial-triggers), kind 7: bits 7:0 the value, 10:8 the type, 12:11 the data bits less 5, bit 13 a parity bit, bit 14 it is odd, bit 15 the protocol: 0 UART, 1 refused ([I2C](#serial-triggers-i2c) with FEATURES bit 13) |
| `50` | ADC_CLOCK | read, write (group 1) | 0 | Bit 0: the ADC's clocks on, while OPEN bit 1 is set. Bit 1: half B's half a period late, for interleaving; taken only while the clocks are off (a write may change it and turn them on). Bits 2, 3: half A, B taken on our falling edge, 4 ns later, instead of the rising one. Bits 5:4: the routing balls, 01 J4 high (CH2 to both halves), 10 G3 high (CH1 to both), 11 taken as 00; low from configuration on, while group 1 is shut and without the PLL's lock. Bit 6: half A's sample taken a clock later, should half B's come 4 ns before it when interleaved. Shutting group 1 clears all but bit 1. Images before stage 5's have no bits 4 to 6: they read 0 |
| `51` | ADC_DATA | read, write | 0 | Bit 0: the ADC gives offset binary, not two's complement. Bit 1: the test pattern instead of the ADC: a 16-bit clock count, A its low byte, B its high one |
| `52` | ADC_LIVE | read | | The sample of the moment: B in bits 15:8, A in 7:0 |
| `53` | ADC_PHASE | read, write (group 1) | 0 | Bits 5:0: how late the ADC's clocks run against ours, in 125 ps, 64 to the period. The firmware writes 3 ([ADC timing](#adc-timing)). How it maps to stock's `D0` is not known. It is reached the shorter way, a step every 136 ns. Reads: bits 5:0 where it is, bit 15 still moving. Kept through resets; a reload starts at 0 |
| `54` | GEN_RANGE | read, write (group 4) | `0A8C` | Stock's `54`: C5 is high for this many clocks of 12,500 (10 kHz), taken over at a period's start; 12,500 and more: always high. Kept while the group is shut, as stock's off keeps it, and by our reset; from configuration on stock's value at 1 Vpp |
| `56` | GEN_OFFSET | read, write (group 4) | `1B0B` | Stock's `56`: the same on D5. Shutting the group, locking and our reset put GEN_ZERO's code here, so reopening puts no old offset back |
| `57` | GEN_ZERO | read, write (group 4) | `1B0B` | Ours: `56`'s code for 0 V at Gen Out, which the shut group holds. Set once by configuration (`FH_GEN_ZERO`, nominal) and then only by the firmware, which gives this unit's own: no lock, reset or lost clock moves it |
| `5B` | GEN_AMP | read, write (group 4) | 0 | Stock's `5B`: the samples' factor, 65536 for one, about mid-scale (below) |
| `60` | FE_ATT | read, write (group 3) | 0 | Attenuators, 1 for 500 mV/div and up: bit 0 CH1, bit 1 CH2, each taken only with its select bit 8 or 9 set. Two changes are at least 100 ms apart: a later request waits, the latest counts. Reads: bits 1:0 the lines as they are, bit 8 a request waits |
| `61` | FE_LINES | read, write (group 2) | 0 | Bits 2:0, 5:3: gain codes of CH1, CH2 (stock's `58`). Bits 9:8, 11:10: coupling, 1 DC, 0 AC, 2 GND (stock's `29`). Bits 12, 13: bandwidth limits |
| `62`, `63` | FE_POS | read, write (group 2) | 0 | Position of CH1, CH2 (stock's `50`, `51`): clocks of 30,000 the line is high, taken over at a period's start |
| `64`, `65` | VRT_TRIM | read, write | 1024 each | Gain of ADC half A, B in 1/1024 (stock's `59`, `5A`), 12 bits signed |
| `66` | VRT_OFFSET | read, write | 0 | Added to each sample first (stock's `B2`, `B3`): half B in bits 15:8, half A in 7:0, signed |
| `67` | VRT_CLIP | read, write | `8080` | Then the limit either way (stock's `B4`-`B7`): half B, half A, 0 to 128 |
| `68` | VRT_POS | read, write | 0 | What a half gives with its channel on GND (stock's `37`, `38`): half B, half A, signed |
| `70` | RD_POS | read, write | 0 | Place in the record, 0 the oldest word; in roll, the ring's own address. Bit 15: an address of the whole memory instead, whatever is shown |
| `71` | RD_DATA | read | | The word there; each read moves on by one |
| `49` | READY | read | | 1 once writes are taken, 0.5 ms after the PLL locks; 0 before, as writes made then are lost |
| `80`-`82` | GEN_STEP | read, write (group 4) | 0 | Stock's: the phase step a clock, f x 2^48 / 125 MHz, low word first; taken whole with the write of `82` |
| `83` | GEN_TABLE_RST | read, write (group 4) | 0 | Any write starts the table over at entry 0 (stock's firmware writes 1). Reads: bits 12:0 the next entry, bit 15 once the end was passed |
| `84` | GEN_TABLE | read, write (group 4) | | Stock's: a write stores bits 13:0 into the next entry (8192, offset binary, `2000` the middle). While the output is off a read gives the next entry and moves on; while it plays, reads give 0 and stay |
| `85`-`87` | GEN_HIGH | read, write (group 4) | 0 | Stock's square engine: clocks held at the half, less 1, 48 bits; taken whole with `87` |
| `88`-`8A` | GEN_LOW | read, write (group 4) | 0 | The same at 0, taken with `8A`. Stock's firmware writes both alike |
| `8B` | GEN_ENGINE | read, write (group 4) | 0 | Bits 3:0, stock's: 0 the table, 1 stock's square engine, 2 ramp and 3 pulse (both play the whole table, as in stock's traced logic, `tools/re/fabric/stockgen.py`: stock's firmware writes 8,191 ramp entries, leaving the last table's 8,192nd, which `gen.c` fills since 2026-12-20); ours: 4 pulse by comparison, 5 trigger out's pulse (`3FFF` in it, else 0); others play the table |
| `8F` | GEN_DUTY | read, write (group 4) | `8000` | Ours: engine 4 gives `3FFF` while the phase's top 16 bits are below this, else 0 |
| `90` | GEN_ON | read, write (group 4) | 0 | Bit 0: the output plays. Off, the DAC's code is `2000` |
| `91` | MEAS_SEQ | read | 0 | Counts the measurement sets published, one with each shown trace pass ("Measurements" below; LIVE: one a picture, the last pass's but for FMAX and FMIN), wrapping; it moves in the clock the screen's columns and points change |
| `92` | MEAS_IDX | read, write | 0 | Bits 6:0: the word MEAS_DATA gives next (the map below) |
| `93` | MEAS_DATA | read | | That word; each read moves MEAS_IDX on by one (127 to 0) |
| `94` | POINTS_IDX | read, write | 0 | Bits 8:0 the column, bit 9 the channel (0 CH1): the screen point POINTS_DATA gives next |
| `95` | POINTS_DATA | read | | That column's top bytes of the highest and the lowest value, bits 15:8 and 7:0, signed; `807F` where it has no span and past column 299. Each read moves on a column, from 299 to the other channel's 0 |
| `96` | FREQ_GATE | read, write | 100 | The counters' gate in milliseconds; 0 counts as 1. A gate ends when its milliseconds reach this, so a smaller value ends a longer gate at its next millisecond |
| `97` | FREQ_LEVEL | read, write | 0 | The counters' levels in ADC counts, signed as TRG_LEVEL: bits 7:0 lane A's (CH1), 15:8 lane B's (CH2, or CH1 with one channel) |
| `A0` | SHOT_LOAD | read, write | 0 | The screen read back, as stock's screenshot: 1 starts at the pixel SHOT_ADDR and clears SHOT_READY, taken only while SHOT_ON. Pixels are made as read, as the panel shows them (traces and graticule included); the first is ready within 5 µs (the walk to SHOT_ADDR). Reads 1 until then |
| `A1` | SHOT_ADDR0 | read, write | 0 | The band's first pixel, 0 the top left, 320 a row: low half |
| `A2` | SHOT_ADDR1 | read, write | 0 | Bit 0: its bit 16 |
| `A3` | SHOT_DATA | read | | The next pixel, RGB565, along the rows (on past the band's 1,920 if read on); the one after is made within 100 ns, quicker than reads come |
| `A4` | SHOT_READY | read | 0 | 1 once the first pixel is made |
| `A5` | SHOT_ON | read, write | 0 | Bit 0: read-back on (stock's firmware waits 100 ms after it, needless here). While on, the read-back has the frame store's MCU port (frame writes are dropped, LCD_DATA gives the word it already holds) and no trace pass starts, so the picture holds. A write to LCD_WRITE turns it off: drawing a frame ends it, as after an MCU restarted mid-read |
| `AA` | METER | read, write | 0 | Stock's `AA`, open (below): bit 0 lets the 54 kHz onto T13, *likely* U15's power; bit 1 on T14, the meter's function line. Held through the lock, our reset and a lost clock, but a write while our reset is held is lost (stock's pad register takes it on the write itself). The firmware notices the reset and writes it again (`src/gwfault.c`) ([The meter's lines](#the-meters-lines)) |
| `AB` | BUZZER | read, write | 0 | Bit 0: 2 kHz on the buzzer |
| `AD` | BACKLIGHT | read, write | 0 | 0 to 1000 of 1,001 steps, 10.4 kHz; more counts as 1000 |
| `B8` | GEN_OFF | read, write (group 4) | 1 | Bit 0 on E6, as stock's (its firmware writes the complement of `90`): E6 is high whenever the output is off, as under stock, and from configuration on while the group is shut, locked or in reset, with or without a clock |
| `C0`-`CC` | PALETTE | read, write | 0 | RGB565 of pixel values 3-15. Values 0 (what lies below shows through), 1 (white) and 2 (black) are fixed. The traces take C2 (CH1) and C3 (CH2), the graticule's border and ticks C7, as in stock; the reference slots CB, the MCU's violet |
| `CD` | PALETTE_DOTS | read, write | 0 | RGB565 of the graticule's dots and centre axes, as stock's `CD` |
| `D0` | TRACE_CTRL | read, write | 0 | Bit 0: CH1's trace shown; bit 1: CH2's; bit 2: the graticule; bit 3: hold the columns (no new pass). A write also applies D1-D8 and DD as written so far, from the next pass. Bit 4 reads 1 while a pass runs; bit 5 while a record is shown (below); bit 6 once a pass of the record shown now, with the view applied, is on the screen (a record completing, or a capture writing over the shown one, clears it). Bit 7: LIVE, every record that completes is drawn and a frame shows them all ("Captures that repeat" below); bit 6 then reads 1 from the first such picture on. Bit 8, with LIVE: passes go on joining, no frame swaps them in, and bit 4 also reads 1 while a record waits for its pass; the write that clears it only ends that and starts nothing again |
| `D1` | TRACE_START0 | read, write | 0 | START bits 15:0: the edge before column 0, in 1/256 record points, signed; D3 holds bits 31:16, of which 28:0 count |
| `D2` | TRACE_STEP | read, write | 0 | Points a column, 8.8 (`0100` one point); with D8 below it, 8.16. 0 in both counts as one point |
| `D3` | TRACE_START1 | read, write | 0 | START bits 31:16 |
| `D4`, `D5` | TRACE_GAIN_A, _B | read, write | `0100` each | Rows a channel's 8-bit sample count, 8.8: `0100` one row a count; a high-resolution sum counts as 1/256 of a sample |
| `D6`, `D7` | TRACE_POS_A, _B | read, write | 0 | Rows a channel's 0 is raised, signed |
| `D8` | TRACE_STEP_FINE | read, write | 0 | Bits 7:0: the step's 8 bits below TRACE_STEP's, so a step of 0.025 point (5 ns/div) is `0006` `66` (0.02 % short) where `0006` alone was 6 % short. 0, its reset, leaves TRACE_STEP's meaning as it was |
| `D9` | REF_SHOW | read, write | 0 | Bit 0: reference slot 0 shown; bit 1: slot 1 ([Reference slots](#reference-slots)) |
| `DA` | REF_IDX | read, write | 0 | Bits 8:0 the column, bit 9 the slot: where REF_DATA writes next |
| `DB` | REF_DATA | write | | That column's span: top row in bits 15:8, bottom row in 7:0; top below bottom (`FF00`, the contents after configuration) draws nothing. Each write moves on a column, from 299 to the other slot's 0. Reads 0 and move nothing |
| `DC` | TRACE_PERSIST | read, write | 0 | Bit 0: [persistence](#persistence), the highest and lowest row each column has reached stay on the screen. Bit 1, written 1: forget them; it reads 1 until they are, so writing `3` starts again. Switching on forgets too |
| `DD` | TRACE_INTERP | read, write | 0 | Bit 0: the traces follow the [sin(x)/x curve](#the-sinxx-curve) through the points instead of straight lines, applied by TRACE_CTRL as D1-D8 are. FEATURES bit 9; older images read 0 and ignore it. Bit 1: a pen of one pixel instead of three square, applied the same way. FEATURES bit 11; older images ignore it and read it as 0 |
| `F8` | PANEL_RESET | read, write | | Any write resets the panel for 0.154 ms; it is also reset once by itself when the PLL has locked. Reads 1 when the panel is out of reset |
| `FC` | PANEL_SETUP | read, write | 0 | A write sends 16 bits to the panel's setup registers, done 53 us after it ([The panel's timing](#the-panels-timing)). One more may wait; the next replaces it. A word waits while the panel is in reset (`F8`). Reads 1 while any is left |

Every other index reads 0 and ignores writes.

**Traces** (LAYERS bit 1 shows them, under the MCU's frame where its pixel value is 0): at each frame's start, unless
one is still running or the columns are held, a pass takes the view last applied and the record shown, reads the record
through its port and shows the 300 columns once all are in. A **point** is one sample of each channel in the record:
a word (two channels; peak and high resolution of one channel), half a word (one channel and interleaved: the earlier
sample in bits 7:0) or two words (peak and high resolution of two channels). A peak point spans its minimum and maximum.
Column c covers START + c x STEP to START + (c + 1) x STEP, its edges placed to 1/65536 point (STEP 8.16, START's
1/256 extended): it spans, for each channel, the points inside and the trace's value at both edges, taken between the
two points around an edge in proportion to its 1/256 (rounded down), so columns join and a view zoomed in draws lines. Nothing is drawn where there is no point: before the record, after it, or for the
channel not captured. **Roll** counts points from the ring's address 0 (RD_POS's addresses), so the firmware puts
the newest at the right edge from ACQ_COUNT; once the ring has been written through (ACQ_COUNT at least its 32,768
words), the record has no ends: a point's index is taken modulo the ring's points, so a START below 0 (or whole rings
away) draws the oldest words at the left and runs across the ring's end in time order. A view up to 65,533 points wide
is drawn whole (roll's screen holds 6,000). Before that first wrap, as for any record, nothing is drawn before point 0. A value v (an 8-bit sample times 256, or a high-resolution sum) sits on row 119 - POS - v x GAIN
/ 65536, rounded down; column c's centre is x = 12 + c, so the point at x is START + (c + 1/2) x STEP (a trigger on
x 160 needs START = its point - 148.5 x STEP). The pen is 3 pixels square, *likely* as stock's (its two real
screenshots fit it best but not exactly). With TRACE_INTERP bit 1 it is one pixel: a column's own span, no row or
column wider, its middle where the wide pen's is. A span reaching past rows 20-219 is cut there, and one wholly outside them
is drawn along that edge row (our choice, to be compared with stock); x 11 and 12 get no pen from columns before 0.
CH1 is drawn over CH2. To change the view: write D1-D8 and DD, then TRACE_CTRL; bit 6 tells when it shows. A pass takes a clock
a point: up to about 270 us for two channels, 530 us for one channel and interleaved (65,536 points), all before
the frame's first row (0.91 ms after its start). With the curve it takes about 115 us whatever the view, 124 at most.

A pass draws the record shown at its start, and goes on when the next record completes in the other half (that one is
drawn from the next frame). A capture that would write the half it reads, or the whole ring (a long capture, roll),
waits in ACQ_STATUS 1 until the pass is done (at most 530 us), so captures back to back still let every pass show. Only a
capture begun in the very clock a pass starts ends that pass unshown.

**Measurements** come from each trace pass, over its **points in view**: those it takes into columns 0-299, from the
first after START's own to the one at or before START + 300 x STEP, inside the record (roll's ring once written
through: every one, in the order drawn). For each channel a point has (one
channel's formats: only that one) they use its values as the traces do, 16 bits signed (an 8-bit sample times 256, or a
high-resolution sum): a peak point's low and high, any other's one value as both. A point's index counts from 0, the
first in view. The set is published as the pass shows, MEAS_SEQ moving on; a pass that ends unshown publishes nothing.
To read: MEAS_SEQ, MEAS_IDX, the words, MEAS_SEQ again; equal, the words belong together (no word holds another's half).

| Word: CH1, CH2 | Name | Meaning |
|---|---|---|
| 0, 32 | MAX | The largest high; `8000` with no points |
| 1, 33 | MIN | The smallest low; `7FFF` with no points |
| 2-4, 34-36 | SUM | Of low + high, 48 bits signed, low word first: the mean is SUM / 2N |
| 5-7, 37-39 | SUMSQ | Of low² + high², 48 bits: the RMS is the root of SUMSQ / 2N |
| 8-9, 40-41 | N | Points, 32 bits |
| 10, 42 | RISES | Rising edges (below), up to `FFFF` |
| 11, 43 | FIRST | The first one's point index (0 without) |
| 12, 44 | LAST | The last one's: the period is (LAST - FIRST) / (RISES - 1) points |
| 13-14, 45-46 | HIGH_SUM | Points from a rise to the next fall, summed, 32 bits |
| 15, 47 | HIGH_N | How many, up to `FFFF` |
| 16-18, 48-50 | LOW_SUM, LOW_N | The same from a fall to the next rise |
| 19-21, 51-53 | RISE_SUM, RISE_N | Rise times, the same way (below) |
| 22-24, 54-56 | FALL_SUM, FALL_N | Fall times |
| 25, 57 | FMAX | The largest high over every pass joined in the picture shown; MAX where it is one pass's. 0 in an image without FEATURES bit 3 |
| 26, 58 | FMIN | The smallest low, the same way |
| 64-69, 72-77 | | The counters of CH1, CH2: SEQ, EDGES (2 words), CLOCKS (3 words, bits 33:0) |

Other words read 0.

- **Levels**, for each channel from its last published set with points (before one: MAX = MIN = 0): the middle (MAX +
  MIN) / 2 rounded down, the hysteresis the larger of (MAX - MIN) / 8 rounded down and a count of the record that set is
  of, the upper and lower levels the middle plus and less it. A count is 256, and in high resolution the samples a sum
  takes where they are fewer (DIV with one channel, 2 x DIV with two or interleaved, before ACQ_SHIFT, which such sums
  don't need; images built before 2026-12-19 take 256 there too); 10 % is MIN + (MAX - MIN) x 205 / 2048 and 90 % MAX less the same, rounded down.
  So a pass judges edges by the levels of the shown pass before it: after a change of signal, the second set counts.
  The same after a change between high resolution (levels in sums) and 8-bit points: the first set's edges and widths
  are judged by the other format's levels.
- **Edges:** a rise where a point's high reaches the upper level (at or above) while the low state holds, a fall where its
  low reaches the lower level (at or below) while the high one does; at most one a point. A pass starts in neither
  state: the first point that reaches a level sets it (the lower if both), with no edge. Widths are counted only between
  two edges in view.
- **Rise time:** from the last point whose low is at or below 10 % to the first after it whose high is at or above 90 %
  (one at or below 10 % between starts it again); fall time the other way round. A point first ends one, then may start
  the next, so with MAX close to MIN every point does both: ignore the times of a flat signal.

**The frequency counters**, CH1 on lane A and CH2 on lane B (in a one-channel mode both lanes carry that channel's
samples), take the live samples after the vertical scaling, every clock, whether a capture runs or not. Each follows its
FREQ_LEVEL as the trigger its level, not the measurements' levels (owner, 2026-12-18): a rise is a sample at or above
the level after one at or below the level less TRG_HYST as written (12 counts at least, whatever is written; no AC
coupling). The firmware writes each channel's own DC trigger level there. A reset clears the counts. In each gate it
counts the rising edges after the first (EDGES) and the clocks of 8 ns from the first to the last (CLOCKS): the
frequency is EDGES x 125 MHz / CLOCKS, none with EDGES 0. Both publish at the gate's end, their SEQ moving on together;
gates follow each other from the reset, and a rise in the clock that ends a gate is the next gate's first. Read SEQ, the
words, SEQ again.

**The 600 screen points:** for each column and channel, the top bytes of the highest and the lowest value of the span its
trace is drawn from (interpolated edges included, before gain and position), as stock's 300 minimum and maximum pairs a
channel. They are written with the columns into a bank not shown and change with them, so POINTS_DATA gives what the screen
shows: read MEAS_SEQ before and after, which moves in the same clock. Write 0 to POINTS_IDX and read 600 words: CH1's
columns 0-299, then CH2's.

The **graticule**, as stock's real screenshots show it (every one of about 45,000 comparable pixels in two of them): the
border at x 10 and 311, y 19 and 220 (the bottom one hidden there by the menu: *likely*) and ticks 2 pixels deep inside
it every 5 pixels from it, all in C7's colour; dots every 5 pixels on the lines every 25 from the border, and the centre
lines x 160 and y 119 drawn 3 pixels wide, in CD's colour. The area's last column and row take no ticks or dots.

**A record word** holds two 8-bit signed samples (in high resolution one 16-bit sum), and covers a window of time:

| Mode | Word: bits 15:8, 7:0 | Window |
|---|---|---|
| Two channels | B, A | DIV clocks, sampled in the first |
| One channel | the later sample, the earlier | 2 x DIV, sampled in the first clock of each half |
| Interleaved, DIV 1 | B, A (4 ns after A) | 1 clock |
| Interleaved, DIV 2 or more | as one channel, from half A | 2 x DIV |
| Peak, two channels | two words: B min, A min; then B max, A max | 2 x DIV for the pair; PRE and POST must be even |
| Peak, one channel or interleaved | max, min | 2 x DIV; interleaved, over both halves |
| High resolution, two channels | two words: A's sum, then B's, each of 2 x DIV samples | 2 x DIV for the pair; PRE and POST must be even |
| High resolution, one channel | the sum of DIV samples | DIV |
| High resolution, interleaved | the sum of both halves' 2 x DIV samples | DIV |

A high-resolution word is a signed 16-bit sum, rounded half up (towards plus infinity), shifted right by ACQ_SHIFT and
clipped: the firmware, which knows how many samples went in, scales it once a record. Choose the shift so the largest
sum, 128 x samples, just fits 16 bits. The samples summed are the 8-bit ones of the record, after the vertical scaling
has rounded them: their fraction is not kept.

**Roll** (ACQ_MODE bit 6) fills the whole ring without end: it never arms, PRE, POST, DELAY and the trigger are not used
(nor refused, but for trigger kind 7), a force does nothing, and RD_POS is the ring's own address. ACQ_STATUS reads 2 while
it runs and 0 after the stop; bit 3 never sets. Word k since the start sits at k modulo the ring's size. The traces
draw it across the ring's end once it has been written through ("Traces" above). To read the
newest words: read ACQ_COUNT, write RD_POS, then read only words below that count (RD_DATA fetches two ahead, so a batch
read on past the count, without a new RD_POS, can give two stale words). In the two-word formats the count is odd
between a pair's writes; it wraps at 2^32 (34 s at DIV 1), so take differences modulo 2^32; a reader slower than the
writer reads the count again afterwards and drops words older than the count less the ring's size. A stop ends it and
leaves the words. Works with peak detect and high resolution.

**Trigger kinds** (TRG_MODE bits 6:4), each on crossings of the levels with the hysteresis: 0 edge; 1 pulse width: from
a crossing of the level to the next the other way (direction 0 a high pulse, 1 a low one), when the width meets
TRG_COND; 2 runt: passes the lower level up and comes back down without reaching the upper one (direction 1: the same
downwards); 3 window: enters the band between the levels (direction 1: leaves it); 4 slope: from the lower level to the
upper (direction 1: down), when the time meets TRG_COND; 5 timeout: the level stays high after a rising crossing (1 low,
2 either) for T1; 6 Nth edge: the Nth crossing after T1 with none (T1 0: from the start). A sample that passes both
levels counts as crossing the nearer one first. Timeout has no fraction: FRAC's bits 7:0 are 0 (bit 8 still names the
lane). A start counts as a crossing for the Nth edge, so T1 runs from the start. Holdoff runs from the first trigger
after a start, so a burst needs a pre-trigger time of at least its length. A runt is seen only if it rises HYST above
the lower level (falls HYST below the upper). Kind 7: [serial](#serial-triggers) (refused without FEATURES bit 10).

The trigger always compares every sample, whatever DIV is. Its word is number PRE - DELAY of the record (negative: that
many words before its first), and the moment is `SUB` clocks (and 4 ns in lane B) into that word's window, less `FRAC`,
as without a delay. **Refused settings:** POST or DIV 0, more than 32,768 words, mode 3, trigger kind 7 as [below](#serial-triggers), peak detect
with high resolution, odd PRE, POST or DELAY with either on two channels; with REPEAT also roll, more than 16,384 words,
DIV above 255, and interleaved with a DIV other than 1, peak detect or high resolution. A stop before the end, the
delay's included, leaves no record.

**The trigger delay** counts record words, not clocks, so it means the same at every DIV: a word is a window (two in
peak and high resolution of two channels, where it must be even), a window DIV or 2 x DIV clocks (the table below), so
interleaved at DIV 1 a word is 8 ns and two samples. Its 24 bits reach 16.7 million words: stock's largest
horizontal position, 5 million samples from the screen's centre, is 5 million words with two channels and 2.5 million
with one. With PRE 0 and DELAY d, the record begins d words after the trigger's; with d below PRE the trigger sits PRE -
d words in, as PRE - d would put it. While it runs the capture reads 4 and writes its half of the ring (or all of it) as
before, the count moving on.

**A capture:** write the settings (DELAY 0 for a trigger in the record), 1 to ACQ_CMD, poll ACQ_STATUS for bit 3, read
SUB and FRAC, 0 to RD_POS, then read RD_DATA as often as there are words: 32,768 take about 5 ms.

**The record read and drawn is the last complete one**, from the moment bit 3 of ACQ_STATUS sets. A capture of at most
half the ring (16,384 words) that follows one such writes the other half, so the last record stays readable and drawn
until the new one is complete, and stays after a stop or a refusal. A longer capture, or roll, writes over it as it
begins: no record is shown until it completes (roll shows its ring at once); it waits first for a trace pass then
running, as above.
Its length is PRE + POST as taken at the start. Readout follows the record shown: one that completes during a read of
the last changes the words under it, so read a record before starting the capture that may complete during it, or
check bit 3's rise in between.

**Captures that repeat** (ACQ_MODE bit 7, FEATURES bit 2): each record that completes starts the next capture with the
settings the start took; ACQ_WAIT alone is read again. A start takes new settings, a stop ends it at any moment and
leaves the last complete record, with its values in ACQ_RECORDS and ACQ_PLACE. The trigger is not cleared between two
captures: holdoff, the AC mean and the Nth edge run on. ACQ_STATUS bit 3 is set only for the clocks between a record and
the next capture, so count records with ACQ_RECORDS.

With TRACE_CTRL bit 7 (LIVE) a pass draws every record that completes, with ACQ_PLACE added to START (so START is
written as if every trigger sat at its word's start), and each has its own trigger on the same x. The passes since the
last picture are joined, each column the highest top and lowest bottom row, and the picture changes once a frame, at
its start or as the pass then running ends. A pass takes at most the points in view, a capture at least 16,384 clocks
at full depth, so every record is drawn; a shorter capture waits for the pass, as above. Of the measurements shown with
a picture FMAX and FMIN are over all its records, the others and the 600 points its last one's. A write to TRACE_CTRL
drops what was joined and not yet shown: the next record starts the picture again and the old one stays until then.
Hold (bit 3) and the screen's read-back start no pass and change no picture. After a stop with LIVE left on, the next
frame's picture has every record since the last change of picture, and stays. A stop during a picture's last pass with one more
record waiting gives that record's pass to the same picture first, so no picture of it alone follows. MEAS_SEQ tells the change of
picture, up to three passes after the panel's frame began. A picture's last pass draws the record waiting, else the newest once more,
for its bright rows; a record that completes meanwhile ends that second kind and takes its place, so no capture waits for it.

**Without an ADC** (its balls are not confirmed): set ADC_DATA to
2, and each word is the one before plus DIV, which tests memory, trigger and readout over the bus alone.

**The generator** keeps stock's indexes and meanings, so stock's driver (`src/gen.c`) works unchanged after UNLOCK and
OPEN bit 4. A 48-bit phase advances by GEN_STEP every clock (8 ns); its top 13 bits pick the table's entry. Engine 4
compares the phase instead. Engine 1 is stock's square: the phase stops for GEN_LOW + 1 clocks at 0 and GEN_HIGH + 1 at
the half (no hold carries over from another engine), so with stock's fixed step `0E38 E38E 38E3` (9 clocks a half's
walk) a half period is GEN_HIGH + 10 clocks, as stock's firmware counts it (125 MHz / 2f less 10). A sample s becomes
the code s x GEN_AMP / 65536 + (`FFFF` - GEN_AMP) / 8, both rounded down: as stock's (the offset term
and the multiplier's inputs traced, its product's bits *likely*; stage 7 measures it), so its
mid-scale while playing is `1FFF` at every GEN_AMP; 8 clocks after its phase. The DAC takes it on the rise
of its clock (E7), which runs from the PLL's lock on and rises 4 ns after the data change.

- **Off is `2000`**, mid-scale: with GEN_ON 0, the group shut or locked, in reset, and without a clock (at once, on
  the pads; the DAC latches it only if a clock edge follows, so a PLL whose output stops with its lock leaves the DAC
  at its last code: the board shows which). That
  is stock's: its DAC registers are cleared by `90`'s bit 0 to their start values, of which only C4's (bit 13) is 1
  ([gateware-tracing.md](gateware-tracing.md#the-balls)). While off the phase rests at 0, so every start begins
  with entry 0: a sine as stock's firmware writes it starts at `2000`, with no step.
- **Shut is stock's off state**, so Gen Out stands at 0 V (since 2026-12-19; before, at about +3.5 V): E6 high, the DAC's
  code `2000`, GEN_RANGE as it was, GEN_OFFSET at GEN_ZERO's code. That holds from the PLL's first clocks on, through
  our reset, the lock, the loader and a lost lock: the PWMs run on whatever clock there is, as a share of a period is
  the same voltage at any rate. What remains: while the FPGA loads (its balls float) and until its clock runs D5 is low,
  about +3.5 V as under stock; if the 10 MHz itself stops, C5 and D5 stay at the level they had that moment, so
  Gen Out goes to one end or the other. Until the firmware's first boot after a load the code is the nominal one.
- **Changes while playing:** GEN_STEP keeps the phase (no jump), GEN_AMP takes effect at once, a table entry when
  next played.
- **Stock's transfer, and ours** (run from stock's traced logic by `tools/re/fabric/stockgen.py`, 2026-12-18): the
  offset term equals stock's for all 332 GEN_AMP values run, and one period of stock's square equals ours for HIGH,
  LOW 100/100, 37/5, 615/615 and 0/0 with the firmware's square table. Different inside, the same out with that table:
  stock holds at entries 1820 and 5916 and forces the flat level, ours at 0 and 4096 from the table. Different, our
  choice: stock takes `80`, `81`, `85`-`8A` alone where ours waits for `82`, `87`, `8A`; a write to `82` restarts
  stock's phase, ours keeps it (no jump on a frequency change); stock's phase runs while off (`90` only holds the DAC
  at `2000`), ours starts at 0; stock's engine 4 plays 0, ours a pulse; stock answers no reads here, and while it
  loads a table it plays the entry being written. Engines 0, 2 and 3 are one in both, and `8C`-`8F` do nothing in
  both. The PWMs of `54` and `56` are stock's traced logic, so this unit's stored values give its duty (`54` `0A8C`,
  `2134`; `56` `1B0B` at 0 V, `17B7` at +0.5 V, `1E4E` at -0.5 V).

**A frame word** holds four pixels of 4 bits, in stock's order: bits 7:4 the leftmost, then 3:0, 15:12, 11:8. The
frame is 320 x 240 from the top row.

**A range change:** VRT_TRIM, then FE_ATT and FE_LINES, FE_POS, the trigger level. Poll FE_ATT until bit 8 is 0 and wait
for the relay to settle before the next capture (stock waits 100 ms before the change and 400 ms after it). With one
channel on, the fields of CH2 and half B carry CH1's values, as with stock.

**Why the display sits at stock's indexes:** Owon's bootloader waits for `49` without a time limit in its install mode,
and FreeHDS's resident loader draws its screen through `01`, `02` and the palette (`src/loader/loader.c`). Neither can
be changed by a gateware update, so any gateware must answer them, and `03`, `AD`, `F8` and `FC` with them: the loader
sends the panel its setup. Nothing else is tied to stock.

### Serial triggers

TRG_MODE kind 7 (FEATURES bit 10; UART only): a receiver (`trig_uart.v`) reads the channel's frames, LSB first, and triggers on what
TRG_SERIAL's type says. The conditions are those of Keysight's 4000X for one line, and framing errors (owner, 2026-12-23).

| Type | Triggers in the middle of | When |
|---|---|---|
| 1 start | the start bit | it is still low there: a spike is none |
| 2 stop | the first stop bit | it is high |
| 3 data | the same | it is high and the value (bits past the data's are 0) is, by TRG_COND: 0 equal to bits 7:0, 1 not equal, 2 greater, 3 less. A wrong parity doesn't matter |
| 4 parity | the same | the parity bit is wrong, whatever the stop bit |
| 5 framing | the same | it is low. A break is one of these: the next frame needs the line high first |

The other registers mean something else in this kind, times in clocks of 8 ns whatever the mode:

- **TRG_T2:** the bit time in 1/256 clock (32000000000 / baud), 8 clocks or more: 15.6 Mbaud at most.
- **TRG_COUNT, TRG_T1:** a burst. With COUNT N the frame must also be the Nth after a silence of more than T1 clocks, counted from the middle of the last stop
  bit (after a framing error from the line's rise) to the start bit; every frame counts, right or not. 0: any frame, T1 unused.
- **TRG_LEVEL, TRG_HYST:** the line is high from LEVEL + HYST up and low from LEVEL - HYST down: a signal must pass both.
- **TRG_MODE:** bit 0 is the line's idle level, 0 high, 1 low. Bit 2 the channel; interleaved, half B's samples.
- TRG_HOLD works as for the other kinds, in samples. LEVEL2 is unused.

**Refused:** type 0, 6 or 7, bit 15, a bit time below 8 clocks, AC coupling, the generator as the source.

**The receiver runs on between captures**, also while stopped, so a new one doesn't have to find its place again. It begins afresh at a start whose bit time,
data bits, parity, polarity or channel isn't the last one's, or that follows another kind; another type, value, condition or burst leaves it in step. Then nothing
triggers until it is in step again: 12 bits of silence, or 16 frames in a row with their stop bits. **In traffic without a gap it can fall in at a wrong place and
stay there**, where another bit pair always looks like a stop and a start bit: letters `40`-`7F` alone, or digits alone, do that in 8N1 (more than half of the places to begin at,
simulated), mixed text, hex digits and binary data don't. The line itself can't tell the two apart; a gap of a frame puts it right. Only the first stop bit is
looked at (the decoder checks both). A sender may be 3 % fast at 8 clocks a bit.

**The trigger's place** is a whole sample (FRAC 0), 7 clocks (56 ns) after the bit's middle for every type: the receiver's own delay. The firmware takes it off.

### Serial triggers: I2C

FEATURES bit 13 ([gateware-i2c.md](gateware-i2c.md)); no released image has it yet; run on an HDS242S on 2026-12-25. TRG_MODE kind 7 with TRG_SERIAL bit 15 set. The two channels are SDA and SCL, 1 while idle.

| TRG_SERIAL's type | Triggers at |
|---|---|
| 1 START | SDA's fall, repeated STARTs too |
| 2 STOP | SDA's rise |
| 3 repeated START | SDA's fall, with no STOP since the last START |
| 4 address | SCL's rise at the acknowledge of the first byte after a START, when it fits |
| 5 data | the same of any later byte, when its address fitted, the byte before it does, and its value is, by TRG_COND, 0 equal to bits 7:0, 1 not equal, 2 greater, 3 less |
| 6 any byte | the same of either, when the address fits |

- **TRG_SERIAL:** bits 7:0 the value (0 where its mask is 0), 10:8 the type, 12:11 must be 3, bit 13 only acknowledged bytes (4 to 6), bit 14 only ones that are not, bit 15 set.
- **TRG_T2:** bits 7:0 the address byte as sent (address x 2, + 1 to read), 15:8 its mask, 23:16 the value's mask. A mask's 0 bits don't matter: address mask `FE` is read or write, `00` any.
- **TRG_T1:** bits 7:0 the data byte before the one compared, 15:8 its mask; 0: any, or none.
- **TRG_COUNT:** for data, the Nth byte after the address; 0 any.
- **TRG_MODE:** bit 2 SDA's channel, SCL is the other. Bit 0: both lines upside down. **TRG_LEVEL** is SDA's level, **TRG_LEVEL2** SCL's, TRG_HYST both's.
- TRG_HOLD as for the other kinds.

**Refused:** type 0 or 7, bits 12:11 not 3, interleaved samples, AC coupling, the generator as the source.

A line's change counts once it has lasted 6 clocks (48 ns). A START or STOP counts when SCL is still high 7 clocks after it. The receiver runs on between captures; a start with another T2, acknowledge,
channel or polarity begins it afresh, and then only STARTs and STOPs count until the first START. **The trigger's place** is a whole sample, 18 after the first one past the threshold, for every type; the firmware takes them off.

### Segments

With ACQ_MODE bit 8 each trigger fills the next slot of the memory and the capture re-arms by itself. A slot is a ring of 128 << k words
at slot x its size; N + 1 slots are used in turn, so N complete ones are held while one fills. N is 2 to 239, 123, 62, 30, 14, 6 and 2 for
k 0 to 6. A start is refused (ACQ_STATUS bit 5) with N past that or below 2, PRE + POST past a slot, roll or REPEAT; there is no auto
trigger. A start forgets the segments held, a refused one doesn't.

**An entry** is 8 words at the address with all ones above, then not-slot in bits 10:3 and the word in bits 2:0 (RD_POS bit 15 reads it):

| Word | Holds |
|---|---|
| 0 | The address of the oldest word, within the slot |
| 1-3 | The time stamp, low word first: clocks of 8 ns from the run's start to the trigger's sample, plus a fixed few |
| 4, 5 | ACQ_SUB of its trigger, 25 bits; bit 15 of word 5: by a real trigger |
| 6 | ACQ_FRAC |
| 7 | 0 |

**Reading while it runs:** nothing waits for the MCU. Read SEG_DONE and SEG_COUNT, the entry and the words raw, then both again: a segment of age
a (0 the newest) is whole if at most N - 1 - a more completed since. The capture does wait for a trace pass on the slot it would fill.

**Stopped, or N in:** SEG_FIRST, SEG_PLACE, then SEG_SHOW shows a slot. To show several as one picture: TRACE_CTRL with bits 7 and 8, then for each
one SEG_SHOW and TRACE_CTRL read until bit 4 is 0, then TRACE_CTRL with bit 7 alone.

### The sin(x)/x curve

With TRACE_INTERP bit 0 a pass draws the band-limited curve through the points where the lines would run straight from one to the
next: `trace_sinc.v` makes 1,201 values, one each quarter column from START on, and the pass takes these as its points, four to a
column. **The gateware draws lines all the same** for a peak record, a ring written through (roll), and a STEP above one point.
It doesn't know the rest: that a record is decimated (DIV above 1), where the curve would show ringing the signal hasn't, or that roll
has not yet filled its ring, so the firmware leaves the bit off there.

- **A value** at place x (in points, START + j x STEP / 4) is taken at the nearest 1/64 point: with p = x x 64 + 1/2 rounded down, t = p / 64
  rounded down and phase p modulo 64, it is the sum over i = 0 to 15 of coefficient[phase][i] x point[t - 7 + i], plus 256, shifted right by 9, and
  cut to 16 bits. The coefficients are `gateware/tools/sinc_coef.py`'s, the same in `src/sinc_coef.h` for the firmware. At a point itself
  the value is the point.
- **At the record's ends** the first and last points stand for those beyond. Nothing is drawn before the first point or after the last.
- **All that comes from a pass comes from the curve:** the rows, persistence, the 600 screen points and the measurements. The curve goes past its
  samples where the signal does, so maximum and minimum may too. **A point of the measurements is then a quarter column:** N, FIRST, LAST,
  the widths and the rise and fall times count quarter columns, FIRST from column 0 even where the record begins later.
- **The record doesn't change:** RD_DATA, the trigger and the frequency counters see the samples.

### Reference slots

Two reference waveforms drawn by the gateware in its own layer (LAYERS bit 1), in CB's colour, over both traces and the
graticule and under the MCU's frame: where FreeHDS's references sit under stock's gateware, which it draws on its
frame over stock's traces. Each slot holds 300 columns of a span of rows, as the MCU computes them (the reference's
points, scaled when it follows its channel, each column joined to the one before): column c at x 11 + c, its rows
from top to bottom, cut to rows 20-219 as the traces are. The firmware's references R1-R4 go to the slots as they are
shown, the first two shown in the slots, the others drawn by the MCU (owner, 2026-12-18: two in the gateware, more by
the MCU). Nothing else changes a slot: no capture, pass or reset clears it (a reset only hides both), so a column
keeps its span until written. To load one: REF_IDX at its column 0, 300 words to REF_DATA (600 for both slots from
slot 0's), then REF_SHOW. A slot is one memory, read by the panel as the MCU writes it, so a frame can show it half
written; the firmware writes only while no screenshot reads back (`A5`). Each slot is one ERAM9K.

### Averaging

With ACQ_MODE bit 9 each capture is added to a running average and the next one starts by itself, until a stop, or with AVG_SHIFT bit 8 until N are in.
The record is the average, in high resolution's format (a word a value, 256 a count; with two channels A then B), one point each DIV
clocks in either case. PRE, POST and DELAY count its words. They must be even, PRE + POST at most 16,384.

- **The step:** average += (256 x sample - average + half) >> g, where g grows 0, 1, 2 ... as the captures double, up to log2 N.
- **Each capture is laid on its own trigger,** to the nearest sample, so ACQ_PLACE is 0 and only its bit 15 tells: by a real trigger.
- **A capture without a real trigger** (Auto's or Force's) replaces the average, and AVG_COUNT is 0 after it.
- **One record a start:** ACQ_RECORDS counts, and TRACE_CTRL bit 6 clears, with the first average only. So LIVE stays off: each frame's pass draws what is in.
- **A stop** drops the capture under way; an average being formed is finished first, up to 0.2 ms later. ACQ_STATUS bit 3 is 1 only once nothing more comes.
- **Refused** (ACQ_STATUS bit 5): log2 N 0, 6 or 7, peak, high resolution, roll, REPEAT, segments, interleaved at another DIV than 1, and the above.

### Trigger out, and the generator as source

**The pulse** starts for each real or forced trigger a capture takes, REPEAT's, segments' and averaging's too, not for Auto's own. It comes on the terminal
5 clocks after the capture takes the trigger, some 13 after the sample. The board inverts E4 on its way to the terminal, so E4 carries pulse and cycle
inverted; the terminal falls at once but rises some 1.35 us after E4 falls, and slowly ([design](gateware-design.md#trigger-out-and-the-generator-as-a-trigger-source)). A trigger within a pulse doesn't lengthen it. On Gen Out it is engine 5, behind
everything that holds for the others: GEN_AMP, GEN_OFFSET, GEN_ON, GEN_OFF and the group's lock.

**The generator's cycle** is high while the table's sample is at or above its middle, before GEN_AMP; with TRIG_OUT bit 3 in the first half of the
phase, one rise a period whatever the table holds. Low while the generator doesn't play.

**As the trigger's source** (TRG_MODE bit 3) it is watched as a signal of 64 and -64 counts, so TRG_LEVEL must be near 0: write 0. Only the edge (kind 0)
and the Nth edge (6) without AC coupling are taken, others refused at the start. ACQ_FRAC is then a constant half sample. TRG_GEN_DELAY is for the way
through the DAC, the cable and the ADC.

### Two levels of brightness

With LIVE a frame's last capture is drawn bright, and what its other captures reached beyond it at half brightness, as persistence's band, which it
joins when that is on. The rows between a column's highest and lowest are filled, so a rare pulse is a dim block, not its outline. Until the first
picture after a start, and while one is being made ready, the joined rows are bright. A picture of one capture looks as without LIVE.

### Persistence

With TRACE_PERSIST bit 0 the gateware keeps, for each column of each channel, the highest and the lowest row its trace
has had, and draws what lies between at half the trace's brightness (its palette colour's bits moved down one), under
the graticule and both traces; CH1's over CH2's. A read-back (`A0`) shows it as the panel does. Switching on, or a
write with bit 1, starts again: from the next frame whose picture has the view last applied (TRACE_CTRL bit 6), that
picture alone. Nothing of the band shows until then. So a new view goes to TRACE_CTRL first, then `3` here; the
gateware never clears it by itself on a changed view, gain or trigger. Each frame the panel shows joins what it shows
(the rows are read as they are drawn), so a stopped picture adds nothing new, and a hidden channel's rows still join. A
frame read back during a clear delays it by that frame. Switched off, nothing is kept.

### The panel's timing

`panel.v` gives the panel the counts of stock's V8 image, which runs on both of the owner's scopes and is the reference
since 2026-12-19 (owner; traced by running its logic). The V6.1.0 image it copied before has other ones (336 x 244
clocks, syncs low), and the panel's setup words come from a V8.8 firmware, so only V8's timing is proven with them.

| What | Value |
|---|---|
| Line | 375 pixel clocks, counted from HSYNC's rise: HSYNC high for 4, data enable high for 320 from the 49th clock after it |
| Frame | 264 lines, 99,000 clocks. VSYNC high for 4 lines (1,500 clocks), rising with HSYNC; the first of the 240 visible lines is the 17th (16 lines after) |
| Rate | 125 MHz / 19 = 6.58 MHz: 15.05 ms a frame, 66.5 a second. Stock's 6.494 MHz gives 65.6 |
| Between | Both syncs, data enable and the pixel lines low, as while there is no clock |
| Reset (J12) | Low for 1,000 of stock's pixel clocks (0.154 ms) after our reset and after a write to `F8` |
| Setup port | 16 bits, high bit first, J13 low for 512 clocks of 10 MHz (51.2 us); J14 rises in the middle of each bit. Between words J14 and K12 rest high and J14 doesn't run. A word starts 18 clocks of 10 MHz (1.8 us) after the write to `FC`, or after the panel's reset when it waited for it; a word that waited for another follows it after 3.2 us. None goes out by itself |

In V8 one strobe serves `FC` and `FD`; ours takes `FC` alone, the only one the firmware and its loader write. The frame's
start, from which the trace pass and the frame store's reader run, is the moment VSYNC rises: 16 lines (0.91 ms) ahead
of the first pixel, where a pass takes 0.53 ms at most.

### The meter's lines

T13 and T14 as stock's V8 image drives them (`meter_out.v`, 2026-12-19), so `src/meter.c` works unchanged under either
gateware. **T14** is METER's bit 1, written by meter.c's patterns (1 in mV, ohms and capacitance). It starts low at
configuration and then changes only on a write to METER: no reset, lock or lost clock moves it, as stock's pad register
written by `AA` alone, so meter.c's copy of `AA` stays true. **T13** is a 54.0 kHz wave (1,204 clocks of 8 ns high, 1,111
low) **while METER's bit 0 is 1, and low otherwise**: a counter running freely from configuration gates a register fed
by the bit, so the wave's phase is the counter's, not the write's, and turning it on can give a short first pulse. It is
*likely* the drive of U15's power supply: meter.c treats the bit as "U15 on" and clears it to save the battery. V6.1.0
seemed to run it under no register: a wire our chip map lacks, read as constant 1 until 2026-12-19.

**Ours differs in one thing:** T13 is low while the PLL's lock is lost, clock or not, then goes on by METER's bit. Stock's
would stay at the level it stopped at, and a converter's drive must not stay high.

**Open, not a group of the lock:** the meter's lines keep stock's meaning bit for bit, so a write from stock's code or
an older FreeHDS means here what it meant there, which is what the lock guards against; stock drives them from
configuration; meter.c writes `AA` and nothing unlocks for it. Neither line reaches a current path: current is chosen
only by the MCU's own pins (`meter.c` `apply_pattern`). `:DEBug:FPGA` refuses `AA` under both gateware.

## ADC timing

Measured on the HDS242S at stage 4 (2026-12-19), both halves clocked together, the probe compensation's low level at codes
-1 and 0. Strays, so the data changing, show only here (phases of 125 ps):

| Half | Taken on the rising edge | On the falling edge |
|---|---|---|
| A (CH1) | 33, 36 | 1, 4, 5 |
| B (CH2) | 63, 0, 1, 3 | 32, 33, 35, 36 |

- Another unit's own margin at these: `tools/host/adctiming.py` ([gateware-bench.md](gateware-bench.md#a-units-adc-timing)). On the HDS242S, warm (0.25.0,
  image 3F13C152, 2026-12-25; the phases with wrong samples, two runs each time; a cold run is open):

  | Half | 9 and 15 minutes on | About 30 minutes on | Smallest clean stretch before / after phase 3 |
  |---|---|---|---|
  | A, two channels (CH1) | 33-37 | 32-37 | 3,625 / 3,500 ps |
  | B, two channels (CH2) | 32-37 | 31-36 | 3,625 / 3,375 ps |
  | A, interleaved | 33-37 | 32-37, 32-36 | 3,625 / 3,500 ps |
  | B, interleaved | 31-36 | 31-36, 30-35 | 3,750 / 3,250 ps |

  Interleaved, the data of both halves changes at the same phases, as expected below. Between the two pairs the change came about one phase (125 ps) earlier, *possibly* with
  heat; the phases at its ends have few wrong samples (1-49), so a run may miss one. The later pair judged each level by its own noise: an error of more than 4 codes would have shown in every half.
- Half B's data changes 32 phases, half a period, after A's: the MXT2088 has such a mode, and samples both halves at the same moment in it.
- So the firmware takes A on the rising and B on the falling edge, at phase 3 (`FH_ADC_PHASE`, `FH_ADC_EDGES` in `src/scope_priv.h`): about 30
  phases from any change on either side, and both bytes of a word are from one moment.
- Interleaved, half B's clock runs half a period late, so its data should change with A's again: both rising. Whether B's sample then comes
  4 ns after A's in the same word, or 4 ns before (a word late), is **open** until stage 5
  (`gw_bench.py adc order`); if before, the firmware sets ADC_CLOCK's bit 6.
- The firmware raises G3, so that both halves sample CH1, only while it interleaves. Stock (`27` = 1) and ours to 0.24.0 did with CH1 alone at every
  timebase. Measured on the HDS242S (2026-12-24, 1 V/div, 125 MS/s, DC in 4 mV steps from -44 to 12 mV): with the level just below code 0 every sixth
  sample read 1 to 1.5 codes low, in 53 of 120 records with CH1 on both halves, 18 with CH1 on half A alone, 15 with CH2 on; at a mean of -0.35 codes the
  noise was 0.7 codes against 0.51-0.56. *Likely* all the data lines switching between codes 0 and -1 couple into the input. A 4 Vpp sine reads the
  same either way; the level moves by 0.2-0.3 codes.

## Rules for new registers

- **What drives hardware obeys the lock.** Relays, DACs, the generator and every other block that moves something
  outside the FPGA takes its writes from `wr_hw` in `fh_core.v`, which is dead until UNLOCK holds the key of this map.
  So stock's code or an older FreeHDS, whose writes mean something else here, can't switch anything. Display, backlight,
  buzzer, scratch, reload and the meter's lines (stock's meaning: [The meter's lines](#the-meters-lines)) stay open.
  It locks again at every reset and reload. A change to the meaning of an existing register raises VERSION, and with
  it the key.
- **Our gateware is up when ID0, ID1 and READY read `4648`, `4453`, `0001`**, in that order: a floating bus that keeps
  its last value can't give three different ones.
- **Tables and records take two indexes**: a position, whose write sets where to start, and a data port that moves on
  by one with each completed read or write. The position reads back, so the firmware can check that N accesses moved
  it by N.
- **A value wider than 16 bits** sits in two neighbouring indexes, low half first; reading the low half holds the high
  one, so the pair belongs together.
- **Every setting reads back** as written; commands (REBOOT_KEY) read 0.
- A block gives its answer at most two clocks after the read address, and 0 for indexes that aren't its own: `fh_core.v`
  merges them with one more register.

**Screenshots:** write 0 to LCD_WRITE, read LCD_DATA 19,200 times (about 3 ms), check the position, read the palette.
That is the MCU's own layer while it goes on being shown. The screen as shown, traces and graticule included, comes
from stock's read-back at `A0`-`A5`.

## Bus timing

The firmware's setup (`src/fpga.c`, the same as stock's: [re/bringup-notes.md](re/bringup-notes.md) section 4) against
what the design needs. The bus is sampled at 125 MHz (8 ns), and the simulation lets the two clocks drift through every
phase.

The firmware's figures come from its registers (`SNCTL0` = `1091`, `SNTCFG0` = `00010914`) at 120 MHz, by the GD32F30x
User Manual (Rev 3.5, figures 21-6 and 21-7, table 21-6). Extended mode is off, so the bus runs in **mode 1**: NOE falls
together with NE, and the access mode A that stock also asks for has no effect.

| Phase | Firmware | Shortest that passed in simulation |
|---|---|---|
| Write: address before NWE falls | 41.7 ns (5 HCLK) | 0 ns |
| Write: NWE low, data valid throughout | 75.0 ns (9 HCLK) | 17 ns |
| Write: address and data held after NWE rises | 8.3 ns (1 HCLK), at least 7.3 | 0 ns |
| Read: NE and NOE low | 141.7 ns (17 HCLK) | 112 ns, a value that changes every clock too |
| NE high between accesses | 16.7 ns (2 HCLK), not measured | 8 ns; 11 ns with every edge up to 4 ns late |

Each was shortened alone, the others staying at the firmware's values. Every bus line's edges arriving up to 4 ns
late, each on its own, gave no error in 20,000 accesses. Counted in: 15 ns from our register or NOE to the data pads
(the limit in `constraints/timing.sdc`, which TD meets on every path), and the data valid 32.2 ns before NE and NOE
rise (GD32F303xx datasheet Rev 3.5, table 4-40; given for the shortest data setup, *likely* the same for longer ones).
**A read has 29 ns to spare**, with the three clocks of read latency `fh_core.v` gives every block (RAM, its output
register, the merge); the simulation reads a value that changes every clock, as ADC_LIVE or a status, and fails if it
still moves when the MCU takes it. LCD_DATA's word is fetched ahead, the frame store's port being shared with the
panel, so it stands ready as a register (`tb_frame` reads it at the shortest timing beside the panel's reads). RD_DATA's answer, which stands still in a read, follows one clock longer (21 ns to
spare), so the first after an RD_POS write gets its new word with NOE falling 16 ns after NWE rises (20 ns with the
edges 4 ns late; `tb_margin`); the firmware gives 25 (24 at the shortest hold). MEAS_DATA's next word is ready three
clocks after a read ends, POINTS_DATA's two: in time for back-to-back reads at the shortest timing above (`tb_freq`; one
clock later fails there, two at the firmware's). Keep the firmware's timing until the bus works on the board.

- **NE high is all that separates two reads.** If no 8 ns sample sees it, two reads merge and the second returns the
  first one's value. The manual gives the 2 HCLK for this mode in table 21-6, but the register's description speaks only
  of the multiplexed mode: measure NE on the board (possible today, with stock's gateware) before a block relies on it.
- The data lines are driven only while NE and NOE are both low, straight from the pads, with or without a clock.
- A write is taken once, after NWE rises, from the last sample with NWE low.
- A read's answer stops changing a fixed number of clocks after the strobe is seen, so the MCU never samples a value
  in motion. In the access mode A, NOE low only 100 ns, a value that moves needs a longer read than the firmware's.
