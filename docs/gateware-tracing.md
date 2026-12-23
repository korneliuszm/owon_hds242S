# What every FPGA ball does, traced from stock's bitstream

Found by reading the routing and logic out of Owon's images, offline: V6.1.0's (HDS272S package) on 2026-12-17, and on
2026-12-19 **stock's V8 image, the reference since then** (owner). The HDS25S, HDS242S and HDS272S on V8 firmware run the
same V8 image byte for byte. V6.1.0 is the second witness; [V8 against V6.1.0](#v8-against-v610) lists where they differ,
and everything else here holds for both. **Nothing here is checked on the board yet.** Seven older images for the 242 and
272, up to V6.1.0, use every ball below for the same thing where the trace reaches (R14 is constant 0 or unused in all
but V6.1.0 and V8). The three for the 100 MHz models share only part of it. It doesn't replace the confirmed pin map that a pin file needs (AGENTS.md).

## The balls

| Balls | Signal | How sure |
|---|---|---|
| C15 C16 E16 F15 C11 A11 B12 A12 C13 A13 B14 C10 E10 A14 B15 B16 | MCU data D0-D15 | traced; every carry chain agrees |
| E11 D11 D12 G14 F14 F13 E13 H13 | Register index bits 0-7 (A16-A23) | 106 of the 108 registers decoded are documented ones; the next best order gives 92 |
| D14, E15, D16 | NE, NOE, NWE | traced: every write needs D14 and D16 low; the data balls drive only with D14 and E15 low, at 63 indexes, every one documented as only read among them |
| T7 | Main clock input | *likely* the 10 MHz oscillator |
| H1 H2 J1 J3 K1 K2 L1 M2 / E1 D1 C2 C1 B2 B1 A2 A3 | ADC bits 0-7, CH1 / CH2: two's complement, a sample per clock | traced |
| H3, F1 | Clocks to the ADC's two halves | inferred: clock outputs on the 125 MHz clock |
| J4, G3 | High while only the other channel is on: `27` = 1 (CH1) raises G3, 2 (CH2) raises J4, both on or off raises neither. They route the inputs: with both low, half B listens to CH2 also when CH1 is alone (bench, 2026-12-19), so high *likely* sends the lone channel to both halves. Not a power-down | traced in V8; in V6.1.0 a pad reset of unknown polarity hides it |
| L12 L13 M14 M13 G16 / H14 H16 H15 J16 K14 K16 / K15 L16 L14 M16 M15 | Panel blue 0-4 / green 0-5 / red 0-4 | traced; L13 in the other images, M14 through a wire inferred from its likes |
| N16, P16, N14, R14 | Panel pixel clock, HSYNC (high), VSYNC (high; both low in V6.1.0), data enable (high) | traced; names from their timing |
| K12, J14, J13 | Panel setup: serial data (high bit first), clock, select (low), from `FC`'s data; a write to `FC` or `FD` starts it (one strobe serves both), so our firmware's write to `FC` alone does | traced; names from their behaviour |
| J12 | Goes high 1,000 pixel clocks after configuration and after a write to `F8`: *likely* the panel's reset | traced; purpose inferred |
| F16, R12 | Backlight (`AD` / 1000), buzzer (gated by `AB` bit 0) | traced |
| A10 B10 A9 C9 A8 B8 A7 C7 A6 B6 A5 B5 A4 C4 | Generator DAC bits 0-13; while `90` is 0 their registers hold their start values, `2000` (mid-scale: C4's alone is 1), as `sim.py` plays a set/reset (2026-12-18; read as 0 before) | traced |
| E7 | Generator DAC clock | inferred: a clock output on the DAC data's clock |
| E6 | Generator off (`B8` bit 0) | traced |
| C5, D5 | Generator amplitude range (`54`) and offset (`56`), PWM over 12,500 clocks | traced |
| N5, P4 | CH1, CH2 position (`50`, `51`), PWM over 30,000 clocks | traced |
| L4 L3 M4 / F4 F3 E3 | Gain code bits 0-2 (`58`), CH1 / CH2 | traced |
| N1, B3 | Coupling (`29` bits 0 and 2), CH1, CH2 | traced |
| K3, C3 | Attenuator (`2A` bits 0 and 1), CH1, CH2 | traced |
| M3, D3 | Bandwidth limit (`2E` bits 0 and 1), CH1, CH2 | traced |
| T13, T14 | `AA` bits 0 and 1 (meter): T14 is its bit, T13 the 54 kHz pattern below while bit 0 is 1, else low: *likely* the meter chip's power drive ([gateware-registers.md](gateware-registers.md#the-meters-lines)) | traced in V8; in V6.1.0 T13's data wire isn't in the map, so it *likely* does the same; in the older images T13 is the bit itself |
| E4 | A free-running square wave, 10,000 clocks a period, under no register | traced; the probe compensation output, inverted on the board (bench, 2026-12-20: [hardware](hardware/README.md)) |

A PWM output is high while its counter is below the register's value.

## Stock's numbers

V8's, found by running the traced logic clock by clock (`stocknums.py`) and from the PLLs' settings (`pll.py`). "10 MHz" is
the oscillator's frequency (*likely*); every time below scales with it.

| What | Value | How found |
|---|---|---|
| Panel line | 375 pixel clocks. HSYNC high for 4; data enable high for 320, from 49 clocks after HSYNC rises | run, two frames |
| Panel frame | 264 lines, 99,000 clocks. VSYNC high for 4 lines, rising together with HSYNC; the first of the 240 visible lines is the 17th | run |
| Panel start | The timing runs from configuration on; no register starts or stops it | run |
| Pixel clock | 500 MHz / 77 = 6.494 MHz, so 65.6 frames a second. Two such outputs a quarter period apart: N16 is one of them, passed straight through, the panel's other lines change with the other | PLL settings; that these two nets are those two outputs by elimination. **Measure N16 and N14 in stage 1** |
| Setup port (`FC`, `FD`) | 16 bits, high bit first. Select low for 512 clocks of 10 MHz; serial clock 312.5 kHz, rising in the middle of each bit; clock and data high between words. The transfer begins about 18 clocks after the write | run |
| Setup port at start | Nothing goes out before the first write | run |
| Panel reset (J12) | Low from configuration for 1,000 pixel clocks (0.154 ms at 6.494 MHz), then high by itself; a write to `F8` does the same again. So the panel comes up without `F8` | run |
| Backlight (F16) | 1,001 clocks of 10 MHz (9.99 kHz), high for `AD` | run |
| Buzzer (R12) | 2,500 clocks high, 2,500 low of 10 MHz: 2 kHz, while `AB` bit 0 is 1 | run |
| E4 | 5,000 low, 5,000 high of 10 MHz: 1 kHz | run |
| `54`, `56` (C5, D5) | 12,500 clocks of 125 MHz (10 kHz), high for the value | run |
| `50`, `51` (N5, P4) | 30,000 clocks of 125 MHz (4.17 kHz), high for the value | run |
| `5B` | No DAC: a factor on the generator's samples, through a multiplier before the DAC, which adds (`FFFF` - `5B`) / 8, rounded down, so the output stays centred | traced; the sum run; the multiplier's output bits assumed |
| `D0`, `D1` | The write to `D1` resets the second PLL; then it gets as many phase steps as the low byte of `D0` says, one every 16,384 clocks (131 us), the first after one such wait; `D0` bit 8 gives the direction. A step is *likely* 1/8 of its VCO's period, 125 ps at 1 GHz, so `12` is 2.25 ns, and 64 steps are one 8 ns period | run; the step's size from the PLL's settings |
| PLLs | One at x40y0 from the oscillator: VCO 500 MHz, outputs 10, 125, 6.494, 125, 6.494 MHz. One at x0y0: 125 MHz in, four outputs of 125 MHz, *likely* the ADC's and DAC's | settings; the second one's input is inferred |
| ADC sampling | The data balls have double-rate input cells, of which only the first half is used. H3 is the clock inverted, so the ADC is clocked in mid-period; F1 can be either way (interleaving) | traced |

**T13:** 1,204 clocks of 125 MHz high, 1,111 low (54 kHz), from a counter of its own, while `AA` bit 0 is 1; a steady low while
it is 0, as from configuration on. Our `meter.c` takes that bit as "the meter chip on", and clears it to save power.

**Levels after configuration**, before any write: every output is low but J14, K12 and J13, the idle setup port. So generator off (E6), relays, gains, coupling, bandwidth limits, positions, buzzer, backlight and panel
reset all start low. A4 to A10 (the generator's data) give 0 except C4, the top bit, whose register starts at 1: mid-scale.
These are our safe levels. `stocklevels.py` gives each ball's level once
the logic runs (a clock, the panel reset gone high), which stage 2's image takes as pulls.

**Measured by the mapping gateware** (2026-12-19, HDS242S, three runs): all 27 bus lines on the traced balls; T7 carries the
10 MHz clock; the firmware's accesses hold NE low 143 ns and NOE 141 ns on a read, NE 126 ns and NWE 75 ns on a write.

**Left for stage 1** to measure under stock: the pixel clock and frame rate; J4 and G3 with one channel on; T13 with the meter on and off; the size
of a `D0` step; J12 and the picture after a cold start (the main image writes `F8`, which pulls J12 low, after it has
set the panel up: either J12 doesn't clear the setup or that order is wrong); the clocks from HSYNC to data
enable; whether the panel takes a word that comes about 1 us after its reset ends, as ours sends one written during
the reset. The owner can't probe the board (2026-12-19), so the traced values stand, unconfirmed: each is watched through
its effect when ours runs (the picture in stage 3, the meter in stage 3, the channels in stage 4).

**The panel has no frame memory in use:** it is a plain RGB565 panel of 320 x 240, refreshed all the time from the
FPGA's block RAM (the timing in the table above). So our gateware needs its frame store, as built. At least 13 ERAM9K blocks are written from `01`'s data;
the rest of the frame is *likely* in the ERAM32K blocks, which the map doesn't name.

**The attenuators:** K3 and C3 are registers (in the pads in V6.1.0, in the fabric in V8) clocked by the write to `2A` itself, with no enable and no reset.
**`AE` and `7F` reach no ball of the front end**, only, through the capture's logic, the MCU's data and the panel's pixels. So they aren't
the relays' coils; *likely* they hold the capture while a relay moves. `2A` = 1 is a steady level.

**Vertical scale:** `59` and `5A` are no DACs but factors. `59` and half A: sample + `B2`, clipped to `B6`-`B4`, times `59`, and bits
10 and up of the product are used. Half B is *likely* the same with `B3`, `B5`, `B7` and `5A` (its offset is traced, its multiplier isn't).
With coupling code 2 (GND) the sample is replaced by `37` or `38`.

### V8 against V6.1.0

What differs (2026-12-19); all 109 balls, their directions, the bus, the read indexes, the PLLs, the ADC clock's steps, the PWMs,
the gain, coupling, attenuator and bandwidth lines, the buzzer and E4 are the same.

| What | V6.1.0 | V8 |
|---|---|---|
| Panel | 336 x 244 clocks, 79.2 Hz; HSYNC low for 1 clock, VSYNC for 1 line; data enable from clock 10, line 3 | 375 x 264 clocks, 65.6 Hz; sync high for 4 clocks, 4 lines; data enable from clock 49, line 17 |
| Panel reset (J12) | 5,000 pixel clocks | 1,000 |
| Setup port | a `0000` word by itself after configuration; clock always running, low at rest | none; clock and data high at rest |
| T13 | its data wire isn't in the map | the 54 kHz gated by `AA` bit 0 |
| J4, G3 | pad reset of unknown polarity | readable: high while only the other channel is on |
| Output pads | registers in the pads; 8 mA, slow (the ADC's clocks faster) | no pad registers; the DAC's data and clock faster too |
| Write registers | | `F9` (5 bits) and `FA` (16) besides V6.1.0's |

`pinmap.bin` was built with V6.1.0's levels as its pulls. V8's would change five of them, J14, K12, L13, N14 and P16: weak pulls on
inputs of the panel that nothing else drives, so the image stays as it is (owner, 2026-12-19).

**Open:** E4's purpose, and what [Stock's numbers](#stocks-numbers) leaves for stage 1. `86` and `CE` take writes and `3D` and `40` answer reads, though
[re/fpga-registers.md](re/fpga-registers.md) knows no use of them.

## How it works

TD documents no map from bits to wires, but it writes two things for a design of one's own: the routed netlist as text
(`write_pnl`) and the name of every bit it set (`bitgen -info -log_file`). Comparing the two over 237 random designs shows which
bits select which source for each wire and which hold the lookup tables. No TD file is decrypted, and no design contains
anything of Owon's.

| Step | Tool, in `tools/re/fabric/` | Time |
|---|---|---|
| Build random designs (43 `logic`, 30 `clocks`, 46 `edges`, 33 `strobes`, 24 `resets`, 61 `plls`) | `designs.py` (needs TD) | 3-25 s each |
| Learn the map and check it | `fabric.py` | 7 minutes |
| Check the simulator against the `resets` designs' Verilog | `sim.py --check` | 20 s |
| Read an image: bus, registers, each output's source | `trace.py` | 20 s |
| Read an image's PLL settings | `pll.py` | 2 s |
| Run an Owon image's panel, setup port, PWMs and clock steps | `stocknums.py` | a minute |
| Compare an Owon image's front-end balls with ours | `stockfront.py` | 20 s |
| Run an Owon image's generator: phase, holds, table loading, `5B`; `--verdict` compares it with V6.1.0's | `stockgen.py` | 50 s |
| What an image of ours can drive, before it is loaded (stage 2) | `drivers.py` | 10 s |
| Each ball's level after configuration, for stage 2's pulls (to `out/fabric/stock-levels.csv`) | `stocklevels.py` | 35 s |

    export FREEHDS_TD_DIR=<TD install>
    python3 tools/re/fabric/designs.py out/fabric/designs logic 1 40          # then clocks, edges, strobes, resets;
                                                                                 # plls from seeds 1, 1000 and 2000
    python3 tools/re/fabric/fabric.py out/fabric/designs out/fabric/fabric-map.json
    python3 tools/re/fabric/trace.py <image> out/fabric/fabric-map.json --registers --clocks
    python3 tools/re/fabric/pll.py out/fabric/designs <image>
    python3 tools/re/fabric/stocknums.py <image> out/fabric/fabric-map.json
    python3 tools/re/fabric/stockfront.py <image> out/fabric/fabric-map.json
    python3 tools/re/fabric/stockgen.py <image> out/fabric/fabric-map.json --verdict
    python3 tools/re/fabric/stocklevels.py <image> out/fabric/fabric-map.json

- **Checked on six designs left out of the learning**, read from their images alone and compared with TD's netlist: 21,267
  connections right, none open or wrong. An image from another TD version, as Owon's is, can't be checked this way.
- **The simulator** (`sim.py`) gave the same next state as the Verilog in 890,400 cases from 24 designs, with every mix of resets,
  enables, counters and adders. All 149 PLLs of the test designs read back as written (`pll.py`).
- **The generator** (`stockgen.py`, 2026-12-19) finds its places from the logic, back from the DAC's balls, and stops where one
  can't be proven. V8's does as V6.1.0's: phase, staging, holds, engine choice, table loading, `90` and every delay run; only
  the first LOW hold after a write to `82` is a clock shorter. Not run: the memories and the multiplier (its output bits and
  its delay, so when a new `5B` takes effect).
- **`sim.py` had one carry wrong until 2026-12-19:** a subtraction starting in slice 2 of a tile borrowed one too many. No
  `resets` design has one; it showed in V6.1.0's generator as `FFFE` for `5B`'s `FFFF`, which our model and `gen.v` had
  copied. The carry now comes from the cell's table: right on three designs of subtractions made for it, the `resets`
  check unchanged, and `stocknums.py`, `stockfront.py` and `stocklevels.py` give the same for both images.
- **On V6.1.0** 575,946 of 578,294 set bits have a name.
- **Not covered:** the ERAM32K blocks, memory and multiplier settings, a few pads' data wires (`stocklevels.py` calls them
  "unread"), and a pad register's start value and its reset's polarity (`stocklevels.py` says where they decide a ball's level).
- `out/` is not in git: neither the map (4 MB, rebuilt by the steps above) nor anything read from Owon's images but the
  table here.

**For a unit's own image:** `tools/gw_bench.py image <fpgaflash.bin> --numbers`. A backup with the reference's SHA-256 is settled at
once; another image is compared with V8's in everything above.
