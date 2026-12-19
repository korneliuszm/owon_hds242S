# Gateware design: first thoughts

Status: thoughts, 2026-12-16; nothing decided or built. How our own EG4X20 design could be structured, for the core
in [gateware-capabilities.md](gateware-capabilities.md) (64K samples on one channel, 32K on two). The plan and
safety steps are in [gateware.md](gateware.md). Everything here waits on the pin map.

## Repository layout

```
gateware/
  rtl/            our Verilog, one module per file
  rtl/vendor/     thin wrappers for Anlogic primitives (PLL, I/O delay, DDR), each with a simulation model
  sim/            testbenches and models (MCU bus, ADC, DAC, LCD), run with Icarus and Verilator
  constraints/    pins (.adc) and timing (.sdc)
  build.tcl       TD batch flow (as in gateware.md)
tools/gw_build.py copies gateware/ to a build host, runs TD, fetches .bin, .bit and reports
```

- The build host and TD path come from the environment (`FREEHDS_TD_HOST`, `FREEHDS_TD_DIR`), never from the repo.
- Plain Verilog that TD, Yosys and Icarus all accept; block RAM by inference, checked in TD's area report. Keeping
  vendor primitives behind wrappers leaves a path to an open flow if one appears for EAGLE.
- The bitstream's user code carries the git hash; a rebuild must give the same `.bin` apart from it. Our `.bin`
  is a release artifact like `app.bin`, built from the tag; Owon's never enters git.

## Clocks

- The 10 MHz oscillator feeds a PLL: 125 MHz for the ADC, the DAC and almost all logic. Two ADC clock outputs,
  one per converter half, with the PLL's dynamic phase shift for the interleave timing (stock's `D0` does this).
- The LCD pixel clock from the same PLL; the UI frame store crosses to it through dual-port RAM.
- The MCU bus is asynchronous. Sample its strobes in the 125 MHz domain (two-flop synchronisers), and have the
  firmware set EXMC timings long enough for that: each phase at least 3 clocks (24 ns) plus margin. Stock's
  timings, set by the bootloader, are a starting point.
- Few clock domains: sample/logic, pixel, and the JTAG/configuration logic that is the chip's own.

## Two lanes everywhere

The ADC gives two 8-bit samples per 125 MHz clock: CH1 and CH2, or in one-channel mode the two interleaved halves
of CH1 (250 MS/s). Treat that as two lanes, A and B, through the whole datapath: correction, decimation, trigger and
memory always handle two samples per clock, and only the meaning changes. One datapath, no separate 250 MS/s path.

## Record memory

- **All 16 ERAM32K blocks as one 32K x 16 memory**: lane A in the low byte, lane B in the high byte. That is
  exactly 64K samples on one channel or 32K per channel, with no other user of those blocks.
- **The ERAM9K blocks for everything else**: the UI frame if the panel needs one (38), generator tables, FIFOs.
- Ring buffer with the pre-trigger count; the trigger's address and its sub-sample fraction are kept for the readout.
- Decimation writes less often; peak detect writes min/max pairs in the two lanes (half the time span).
- Segments split the address space into N equal parts, each with a trigger timestamp from a free-running counter.

## Trigger

- Each channel gets two thresholds with hysteresis. Crossings give events, which drive a small sequencer: counters
  and comparisons against set times. That one engine covers pulse width, runt, window, slope, timeout, holdoff and
  Nth edge, instead of a separate circuit per type.
- Two lanes means two comparisons per clock in one-channel mode, so a crossing is found to 4 ns before interpolation.
- Sub-sample position: a linear interpolation between the two samples around the crossing, by a small pipelined
  divider (one trigger per capture, so it may take a few clocks). The fraction goes to the readout, and the firmware
  or the trace renderer shifts by it.

## Front end and safety in hardware

- Relay coils pulse for at most a fixed time set in the gateware (stock: 400 ms), whatever the MCU writes.
- The generator output is off at reset, its DAC at mid-scale, until the MCU writes a full setup.
- EXMC data lines are driven only while chip select and read strobe are both asserted.
- The configuration balls (SPI1, PROGRAMN, INITN, DONE) and JTAG stay untouched.
- Optionally: if the MCU stops accessing the FPGA for some seconds, the generator output turns off.

## MCU interface

Keep stock's mapping (`0x60000000 + (index << 17)`, 256 registers of 16 bits) so the firmware's bus setup stays as
it is; the contents are new:

| Indexes | Block |
|---|---|
| `00`-`0F` | System: ID (`FH` `DS`), version, build hash, status, scratch, reboot (`rebootn` with an address) |
| `10`-`2F` | Acquisition: rate, mode, depth, pre-trigger, segments, start/stop, status |
| `30`-`4F` | Trigger: sources, thresholds, sequencer times, sweep, force; trigger address and fraction |
| `50`-`6F` | Front end: DACs, relays, coupling, gain, interleave corrections |
| `70`-`7F` | Readout: start address, count, and a data port that gives two samples per read and moves on by itself |
| `80`-`9F` | Measurements and counter |
| `A0`-`BF` | Generator |
| `C0`-`DF` | Display: frame port, palette, layers, backlight, buzzer, screen read-back |
| `E0`-`FF` | Debug and spare |

- **Settings are staged and applied together** by one write (stock's `10` works that way), so a capture never sees
  half a change.
- **Data ports read from one address**, so the MCU's DMA can copy a record straight into RAM (memory to memory,
  source fixed): a 64K record in about 5 ms without the CPU.
- **An interrupt line to the MCU** would save polling for triggers and readout: only if the pin map finds a spare
  connection.
- The firmware reads the ID first and picks the stock or the own driver, so a fallback to Owon's golden image still
  gives a working scope.

## Display

- If the panel has no memory of its own: the MCU's 4-bpp frame lives in 38 ERAM9K blocks, written through the frame
  port and read out at the panel's timing, with the palette applied on the way.
- Traces: per display column, min and max from the record into a small column buffer, drawn as vertical spans during
  scan-out under the UI frame (pixel value 0 stays transparent, as now). Persistence later, if its RAM is worth it.

## Generator

DDS with a 48-bit phase accumulator; a quarter-wave sine table plus an arbitrary table in ERAM9K; square and pulse
by comparing the phase, not from a table; modulation, sweep and burst as inputs to phase, frequency and amplitude.

## Simulation before hardware

- Models: the MCU bus (register writes and reads with EXMC timing), the ADC (sine, square, noise, an interleave
  mismatch), the DAC (captures codes), the LCD (turns scan-out into PNG files).
- Each block gets a testbench with a reference model; a top-level test replays a firmware register sequence.
- Later: a Verilator model of the whole design behind FreeHDS's host tests, as `tools/re/fpgaemu.py` stands in for
  stock's, so the firmware's new driver is tested before any hardware.

## First milestones

1. Bus and system registers alone (ID, scratch, version): proves the pin map for the MCU bus and the load path.
2. LCD: the MCU's frame on the panel, palette, backlight. FreeHDS's UI works on our gateware.
3. ADC capture into the record, readout by DMA, edge trigger: a trace.
4. Front end and generator to parity, then the rest of the core.

## Open questions

| Question | Matters for |
|---|---|
| Panel interface and whether it holds its own frame | Display design, 38 blocks of RAM |
| A spare MCU-FPGA line for an interrupt, or PROGRAMN | Polling, image switching |
| How stock sets the EXMC timings, and how short they may go | Readout speed, bus sampling |
| MXT2088 S1, S2, DFS wiring | Data format and interleave modes |
| Front-end DAC chips and their interfaces | The front-end block |
