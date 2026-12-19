# What our own gateware could do

Status: study, 2026-12-16; nothing built. What an own design in the EG4X20 could offer over Owon's, and what it
can't, for choosing what to build ([gateware.md](gateware.md) is the plan). Register compatibility with stock is not
required (owner, 2026-12-16). Builds on the earlier study kept at tag `v0.9` (`docs/re/fpga-own-design.md`: toolchain
research, pin-map methods, effort), which is superseded where they differ. *Likely* marks an inference.

## The fixed limits

| Part | Limit | Source |
|---|---|---|
| ADC MXT2088 | Dual 8-bit, rated 100 MS/s; stock runs it at 125 MS/s, 250 MS/s with both halves interleaved on one input | [fpga-registers.md](re/fpga-registers.md) |
| Front end | -3 dB at about 32 MHz; 8 bits at speed; 2 channels, no digital inputs, no external trigger input | [models.md](models.md), the owner's bench notes |
| Generator DAC MS9714 | 14-bit, 125 MS/s (Nyquist 62.5 MHz); stock stops at 10 MHz sine, *likely* the output stage | [hardware/README.md](hardware/README.md) |
| FPGA EG4X20 | 19,600 LUTs; 64 ERAM9K + 16 ERAM32K = 1088 Kbit block RAM; 29 multipliers (18x18); 4 PLLs; no SDRAM (the S variant has it) | DS300, DS303 |
| MCU GD32F303 | 120 MHz Cortex-M4F, 64 KB RAM: it can't hold a deep record, so the FPGA keeps it and the MCU reads pieces | [internals.md](internals.md) |
| MCU bus (EXMC) | 16-bit asynchronous; a frame (38,400 bytes) takes about 3.2 ms, so about 12 MB/s | [internals.md](internals.md) "Frame path" |
| USB | Full speed: about 1 MB/s in practice | |

None of these change with gateware: no more bandwidth, sample rate, bits or channels.

## Sample depth

Stock keeps 4000 or 8000 points, with one or two channels. Block RAM holds 128K 8-bit samples if used for nothing
else (64 x 1K + 16 x 4K), and other features take their share:

| Use | Block RAM | Samples lost |
|---|---|---|
| MCU's 4-bpp UI frame, if the panel has no memory of its own (RGB panel; unknown, see "Unknowns") | 38 ERAM9K | 38K |
| Generator table as stock (8192 x 14) / compact (quarter-wave sine, 4K-point arbitrary) | 4 / 2 ERAM32K | 16K / 8K |
| FIFOs, readout, trigger | about 6 ERAM9K | 6K |
| Optional: persistence buffer, 300 x 202 at 4 bits | about 30 ERAM9K | 30K |
| Optional: FFT, 4K points in hardware | about 4 ERAM32K | 16K |

| Case | One channel | Two channels | Against stock |
|---|---|---|---|
| UI frame in the FPGA, stock-size generator | 64K | 32K each | 8x / 4x |
| UI frame in the FPGA, compact generator | about 76K | about 38K each | 9.5x / 4.75x |
| Panel with its own memory, compact generator | about 110K | about 55K each | 14x / 7x |

What depth buys: the rate held at slow timebases. A record spans 16 divisions; with 64K, full rate (250 MS/s,
one channel) holds to 10 us/div against 2 us/div in stock, and 1 ms/div samples at 4 MS/s against stock's 500 kS/s.

Reading it out: stock reads one sample per bus access through a resampler. Packing two samples into each 16-bit
read takes 64K samples in about 5 ms at the frame writes' pace, so decoding, FFT and measurements over the whole
record stay quick.

Beyond block RAM, slow captures can go to the data flash: several MB at up to *likely* about 100 kS/s (bounded by
sector erase), as a long-record or logger mode. Streaming to a PC over USB is good for about 500 kS/s on one channel,
endlessly.

## Acquisition modes

| Mode | Stock | Own design |
|---|---|---|
| Sample, peak detect | Yes | Yes |
| High resolution (boxcar averaging while decimating) | No | Yes: up to about 10-11 effective bits at slow timebases, where the ADC runs far faster than needed |
| Average over N captures | No | Yes, in the FPGA (16-bit accumulators halve the depth while on) |
| Envelope (min/max over captures) | No | Yes |
| Segmented memory | No | Yes: e.g. 64 segments of 1K, re-armed in microseconds, each with an 8 ns timestamp |
| Roll | From 100 ms/div by itself | Yes, plus endless streaming to a PC |
| Interleave correction | Offset only in the FPGA (`B2`/`B3`); the rest in FreeHDS's code | Gain, offset and timing per ADC half in hardware (fractional-delay filter for the timing skew) |
| Digital bandwidth limit | None on this model | Selectable filters (20, 10, 5, 1 MHz) using the multipliers |
| Equivalent-time sampling | No | Possible for repeating signals, but of little use with 32 MHz bandwidth at 250 MS/s |

## Triggers

Stock: edge, rising or falling; auto, normal, single; DC or AC coupling; fixed 12-count hysteresis; force.

| Trigger | Notes |
|---|---|
| Edge: rising, falling, either | Hysteresis settable (noise reject); HF and LF reject as filters on the trigger path |
| Pulse width: shorter than, longer than, within, outside | 8 ns resolution at 125 MS/s, 4 ns at 250 |
| Runt | Crosses one threshold but not the other |
| Window | Enters or leaves a band |
| Slope | Rise or fall time between two thresholds, compared with a limit |
| Timeout / dropout | No edge for a set time |
| Holdoff | By time or by number of events |
| Nth edge | Nth edge after an idle time |
| Two-channel logic | CH1 and CH2 each high or low against a threshold, AND/OR, with a duration |
| Serial: UART byte, I2C address/data, SPI word (clock and data on the two channels, framed by a gap), CAN ID | Decoders in the FPGA watching the samples live |
| Generator | Trigger on the generator's cycle start, as an internal source |
| Video | Possible from the sync tip; low value |

Sub-sample trigger interpolation places the trigger between samples, cutting the display jitter from up to 8 ns to
well under 1 ns: the biggest visible gain at 5-100 ns/div.

## Measurements and analysis

| Item | Stock | Own design |
|---|---|---|
| Live measurements | 12 items per channel from registers, over the screen's 600 points | All of stock's plus duty, overshoot, top/base from a histogram, cycle RMS, AC RMS, area, edge count; over the whole record |
| Statistics | No | Min, max, mean, deviation over many captures, in hardware at full capture rate |
| Two-channel | No | Phase and delay CH1 to CH2 |
| Frequency counter | Yes (`41`-`48`) | Reciprocal counter; resolution set by the 10 MHz oscillator (tolerance unknown) |
| FFT | MCU only, on a stopped or short read | In hardware (Anlogic's FFT IP is in TD), drawn by the FPGA at many updates a second |
| Maths | MCU only | CH1 +, -, x CH2 in hardware |
| Protocol decode | MCU only, on a stopped record (a running one restarts the acquisition) | Live, in hardware, alongside the triggers above |
| Bode plot | Host software sweeping the generator | Generator sweep plus a digital lock-in (I/Q mixing with the multipliers): fast, with amplitude and phase from the scope's own inputs |

## Display

The FPGA draws the graticule and traces and lays them under the MCU's 4-bpp UI frame. An own design keeps that
split and can add intensity-graded persistence (costs depth, above), dots or vectors, colour gradients beyond the 13
palette colours for the traces, its own graticule styles, XY with persistence, and a far higher capture rate: the
MCU isn't in the loop, so thousands of captures a second can land in the persistence buffer (stock: about 119 a
second at fast timebases). The panel's own refresh stays the limit for what the eye sees.

## Generator

Stock: DDS on 125 MHz, 48-bit phase step, 8192 x 14 table; sine, square, ramp, pulse, arbitrary; no modulation.

Own design: AM, FM, PM, FSK and PWM; linear and log sweeps; bursts of N cycles, triggered by the scope; noise; DC;
phase-continuous frequency changes; a sync with the scope for stimulus-response measurements (the Bode plot above).
Frequency resolution stays about 0.4 uHz. Top frequency and amplitude stay with the analog output stage; small
amplitudes above 10 MHz are worth measuring.

## Logic budget: does it all fit?

Estimates from typical sizes of such blocks in 4-input LUTs, not synthesis results; the first real numbers come from
building the core. 19,600 LUTs, 29 multipliers; keep below about 75 % used so place and route still meets 125 MHz.

| Block | LUTs | Multipliers |
|---|---|---|
| MCU bus and register file, ID, reboot | 600-1,000 | |
| LCD: panel timing, UI frame, palette, trace drawing | 1,500-2,500 | |
| ADC capture, two lanes, interleave correction (gain, offset, timing filter) | 1,000-1,500 | 4-8 |
| Decimation, peak detect, high resolution, averaging | 500-800 | |
| Record memory, pre/post trigger, segments, packed readout | 600-1,000 | |
| Triggers: edge with hysteresis, sub-sample placement, pulse, runt, window, slope, timeout, holdoff, Nth edge, logic | 1,500-2,500 | 1-2 |
| Measurements over the record, statistics, reciprocal counter | 2,000-3,000 | 2-4 |
| Generator: DDS, square and pulse, modulation, sweep, burst, noise | 1,500-2,500 | 2-3 |
| **Core: everything above** | **9,200-14,800 (47-75 %)** | **9-17** |
| Lock-in for the Bode plot | 600-1,000 | 4 |
| Digital bandwidth limit, two channels | 500-1,000 | 8-16 |
| Serial triggers and live decode: UART, I2C, SPI, CAN | 2,000-3,500 | |
| Hardware FFT, 4K points | 2,000-4,000 | 4-8 |
| Persistence with decay | 600-1,000 | |

Verdict: **the core fits with room**, deep memory included; block RAM, not logic, limits it (depth above). **Not all of
it at once**: core plus every optional block is about 15,000-25,000 LUTs and 25-45 multipliers, past the multipliers
and likely past the LUTs. Ways out, in order of preference:

- Leave to the MCU what needn't be live: FFT and protocol decode on a packed 64K read (about 5 ms) are fast enough on
  the Cortex-M4F at screen rates, and it already decodes.
- Share hardware between modes that never run together: the bandwidth filter's multipliers with the lock-in, the
  serial decoders with each other (one active at a time).
- Separate images by mode (next section) for what still doesn't fit.

## Several images

The 2 MB configuration flash holds two full images in the dual-boot layout (the golden one stock's), with about
480 KB free after them; bitgen's compression may make room for a third. Multi boot reloads in a fraction of a second (*likely*;
configuration time not measured), so modes could get their own images: a deep-memory scope, a persistence or FFT
scope, or a tiny image for the meter screen that saves battery. Only if one image can't do it all.

## Unknowns that move these numbers

| Unknown | Moves | Check |
|---|---|---|
| Panel type: RGB without memory, or a controller with its own frame memory | Depth (38K samples) | FPC pinout; the chip behind register `FC`; the pin map |
| Front-end DACs and relay drivers: which chips and how driven | Whether all ranges and trims work at all | Pin map, part markings |
| The 10 MHz oscillator's tolerance (TCXO or not) | Counter accuracy | Marking, or measure against the bench reference |
| A line from the MCU to the FPGA's PROGRAMN (ball H5) | Switching images without a power cycle from stock | Continuity |
| The MXT2088's S1, S2, DFS: FPGA-driven or strapped | Interleave and data-format options | Continuity |
| Configuration time of one image | Image switching | Measure after the first build loads |

## Suggested order

1. Parity with what FreeHDS uses today, deep memory included from the start (32K per channel, 64K on one): the
   memory design is the foundation and costs little extra.
2. Packed readout, sub-sample trigger placement, settable hysteresis: cheap, visible.
3. Pulse, runt, window, slope, timeout, holdoff triggers; high resolution and averaging modes.
4. Generator modulation, sweep, burst; the lock-in Bode plot.
5. Persistence, hardware FFT, live decode and serial triggers, segmented memory: each trades depth or effort, so
   choose by use.
