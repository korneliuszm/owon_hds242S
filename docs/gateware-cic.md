# CIC filters for High resolution

2026-12-25. High resolution stores the mean of the samples between two stored values (a boxcar). That lowers noise, but a signal
faster than half the stored rate still shows up as a slow one. A CIC filter does the same mean two or three times over, which pushes such false signals down
much further. **The design has CIC2 beside the mean since that day (FEATURES bit 14), and the firmware uses it for High resolution
[where it fits](#the-firmwares-part).** It ran on an HDS242S the same day ([results](#on-the-scope)). CIC3 stays a trial.

## The numbers

| | v0.25.0's mean | Mean, these sources | CIC2 | CIC3 | Both, chosen at run time |
|---|---|---|---|---|---|
| False signal's rejection, the case below | 18.6 dB | 18.6 dB | 37.2 dB | 55.7 dB | |
| Least rejection of what folds below a quarter of the stored rate | 10.5 dB | 10.5 dB | 20.9 dB | 31.4 dB | |
| Loss at a quarter / at half of the stored rate | 0.9 / 3.9 dB | 0.9 / 3.9 dB | 1.8 / 7.8 dB | 2.7 / 11.8 dB | |
| Builds | 3 | 6 | 6 | 6 | 6 |
| LUTs, mean of the builds | 14,537 | 14,522 | 14,666 | 14,830 | 14,917 |
| Registers | 10,852 | 10,830 | 10,989 | 11,115 | 11,126 |
| Slices of 4,900 | 4,245 (86.6 %) | 4,247 (86.7 %) | 4,293 (87.6 %) | 4,349 (88.8 %) | 4,354 (88.9 %) |
| from, to | 4,229 to 4,273 | 4,205 to 4,270 | 4,249 to 4,341 | 4,330 to 4,373 | 4,344 to 4,369 |
| Left to 90 % (4,410) | 165 | 163 | 117 | 61 | 56 |
| Setup slack, ns, seeds 0, 1, 2 | 0.124, 0.137, 0.116 | 0.106, **-0.348**, 0.111 | 0.006, 0.132, 0.111 | 0.075, **-0.446**, 0.056 | 0.164, 0.122, 0.118 |
| The same before the start values | | 0.204, 0.170, 0.116 | 0.109, 0.156, 0.120 | 0.125, **-0.152**, 0.006 | **-0.858**, 0.137, 0.104 |

"Before the start values": the same logic without the start values `acquire.v`'s sample registers got later, for the simulator. TD places it anew, so it counts as a second set of seeds.

- **Rejection and droop** are for windows of 125 samples (1 MS/s) and move by less than 1 dB from 13 samples on. The case is the one of the FNIRSI 1013D gateware's
  measurement (a square of 892.857 kHz at 1 MS/s, folding to 107 kHz); our model gives the same 19, 37 and 56 dB, by formula and in the words of a simulated 8-bit square.
- **Noise:** 3.5 bits less for the mean at 1 MS/s, 3.8 for CIC2, 3.9 for CIC3, if the samples' noise is white.
- **Slices tell the forms apart**, LUTs hardly and timing not at all: even the mean missed 125 MHz in one build of six (CIC2 none, CIC3 two, both one). The misses are in the
  measurements, the trace's columns and the bus, not in the filter. They say how full the device is: any of these forms needs a seed picked for it. Both CIC forms have a 48-bit filter
  and still offer today's mean, bit for bit.
- **One round of narrower sums** (before the start values, seeds 0 to 2): CIC3 at 44 bits (to 10 ms/div) met timing three times, 0.120, 0.069 and 0.101 ns with 4,347, 4,302 and 4,326
  slices; three builds don't prove it better. CIC2 at 40 bits (to 200 ms/div) gained nothing sure: 0.127, 0.125 and 0.047 ns, 4,253, 4,286 and 4,300 slices.
- **An I2C trigger** fits beside CIC2: 4,316 slices, timing met in 5 builds of 6 with [its trial's timing remedy](gateware-i2c.md#the-timing-remedy), 2 without.

## What it means on the screen

High resolution keeps 500 values a division, 20 a pixel column. A signal too fast for that rate looks like a slow one of some cycles a division. Sent in at the full height of
200 rows, it stands this high, and a true signal of that many cycles loses this much to the filter:

| Cycles a division | Mean: false signal, loss | CIC2 | CIC3 |
|---|---|---|---|
| 1 | 0.4 rows, 0.00 % | 0.00 rows, 0.00 % | 0.00 rows, 0.00 % |
| 5 | 2.0 rows, 0.02 % | 0.02 rows, 0.03 % | 0.00 rows, 0.05 % |
| 10 | 4.1 rows, 0.07 % | 0.08 rows, 0.13 % | 0.00 rows, 0.20 % |
| 25 (one a column) | 10.5 rows, 0.4 % | 0.55 rows, 0.8 % | 0.03 rows, 1.2 % |
| 50 | 21.9 rows, 1.6 % | 2.4 rows, 3.2 % | 0.3 rows, 4.8 % |
| 125 (a quarter of the rate) | 60 rows, 10 % | 18 rows, 19 % | 5.4 rows, 27 % |

Up to 25 cycles a division, all that can be seen as a wave, CIC2 already leaves less than a row. CIC3's further gain shows only in a stopped record zoomed in, or in a host's FFT.

- **A compensation filter (FIR) isn't called for.** The loss passes 1 % only where the trace is a solid band. The shortest one (3 taps at the stored rate) would halve and more
  than halve it (CIC2 at a quarter of the rate: 1.8 to 0.5 dB), and a host or the firmware can do that on the 8,000 values without the FPGA.
- **Edges:** a step has one value on its way with the mean, two with CIC2, three with CIC3; none overshoots.
- **What stays:** Sample mode still skips samples and folds. So does the ADC itself above 62.5 MHz, before any filter. High resolution starts at 10 us/div.

## Recommendation

**CIC2 in place of the mean, no CIC3, no compensation filter.** It is in the design, for the image with the I2C trigger, and in the firmware. With the I2C trigger beside it, see [there](gateware-i2c.md#recommendation) first.

- CIC2 takes the false signals off the screen for about 130 LUTs and 50 slices, covers every timebase to 2 s/div and leaves the trigger's place exact.
- CIC3's gain can't be seen on the screen. It costs twice as much, stops at 20 ms/div and needs a correction of the trigger's place.
- What speaks for leaving the mean: today's image is proven on scopes, and CIC2 takes about 50 of some 165 slices left, an I2C trigger about 30. Both fit, with
  the timing remedy. CIC2 isn't worth an image of its own; it can ride with the next one.

## How it is built

`gateware/rtl/cic.v` does the mean and CIC2, chosen at run time (`FH_HIRES_ORDERS` 3). Trial forms, never a bitstream: `run.py` and `gw_build.py --orders 5` (CIC3 instead), `7` (both) and `1` (`acquire.v`'s own
sum, without `cic.v`). Written fresh; nothing is taken from the 1013D gateware.

- **K sums, then K differences.** The sums run every clock, wrap and are never cleared. At a window's end each is taken once and its difference to the last window's formed K times.
  One subtraction a clock serves both channels and all stages, the last window's values are in LUT memory, and one rounding shifter serves both channels where the mean had two:
  that is what pays for most of the filter.
- **Carries are split at 24 bits**, the high half working a clock behind. Of the 20 worst setup paths TD lists for a build, the filter has one at most, and never the worst.
- **The first word of a record is settled.** A capture runs K - 1 windows before it counts one (1 value's time for CIC2, 2 for CIC3, of 8,000), so PRE, POST, DELAY and ACQ_COUNT mean
  what they did. Repeated captures and segments do so each time, roll once.
- **The trigger's place.** CIC2's middle is the first sample of the word's window, exactly where SUB, FRAC and ACQ_PLACE count from: nothing to correct. CIC3's lies half a window
  earlier, which ACQ_PLACE takes in, and firmware that works from SUB would have to. **The mean is half a value off** the other way (its middle is the window's), 1/40 of a column;
  only a stopped record zoomed far in shows it, and it stays as it is where the mean is still used.
- **Limits**, refused outside: CIC2 windows of 3 clocks to 2^20 (all timebases to 2 s/div), CIC3 5 clocks to 2^13 (to 20 ms/div); not interleaved. The firmware falls back to CIC2, or to the mean.

| Bits the sums need | 10 us/div | 1 ms | 20 ms | 50 ms | 100 ms | 1 s | 2 s | 5 s | 10 s |
|---|---|---|---|---|---|---|---|---|---|
| Window, clocks | 3 | 250 | 5,000 | 12,500 | 25,000 | 250,000 | 500,000 | 1,250,000 | 2,500,000 |
| Mean | 10 | 16 | 21 | 22 | 23 | 26 | 27 | 29 | 30 |
| CIC2 | 12 | 24 | 33 | 36 | 38 | 44 | 46 | 49 | 51 |
| CIC3 | 13 | 32 | 45 | 49 | 52 | 62 | 65 | 69 | 72 |

At DIV's 24 bits with two channels it would be 58 and 83 bits.

**Checked:** `cic.v` alone, word for word against the model (windows from the shortest to 2^20, one channel and two, every shift); captures and segments with the trigger's place, words and counts;
the whole gateware suite in all four forms; `tb_mean`, the capture with and without `cic.v` side by side on the same samples: with ACQ_SHIFT as firmware up to 0.25.0
writes it, or never written, 600 records come out the same word for word; and faults put in on purpose, six in `cic.v` and six in `acquire.v`, each found. The figures above come from `gateware/sim/cic_model.py`.

## The firmware's part

Built on 2026-12-25 (`scope_hw_fh.c`), tested on the Verilated core and on an HDS242S.

- **It replaces the mean, with no new menu row or command.** Hi-res stays Hi-res (`ACQ:TYPE HRESolution`), its stored setting as it is. It is CIC2 where the image has it (FEATURES bit 14)
  and the window has 3 to 1,048,575 samples a channel, else the mean: above some 4.1 s/div, and with one channel at 8 to 11.9 us/div with `ACQ:MDEP 4000` (2 samples).
- **Registers:** ACQ_SHIFT (`18`) bits 5:0 the shift, wider by one bit, bits 9:8 the filter: 0 the mean, 1 CIC2 (2 and 3 refused). It starts at 0, and firmware up to 0.25.0 writes the shift alone, so it gets the mean.
  An image without the bit gets the same writes as before.
- **The scale:** a count is N^2 / 2^shift in a word instead of N / 2^shift, the shift the smallest that leaves 256 or less. `cic2()` works N^2 out once per setup, in 64 bits, and keeps its upper 22 bits in `nsum` with a
  shift of 14 at most. So the trace's gain, the zero line, readings and the record readout (`hres_count`) keep their 32-bit arithmetic; the error is under 1 in 2 million.
- **The place** needs no correction: an edge stands where Sample mode has it, half a value later than the mean drew it.
- **The mean, for a comparison:** `:DEBug:FPGA 9,19790` (`4D4E` in SCRATCH, a register nothing else in the image reads) and then a change of `ACQ:TYPE` to HRES give the mean. SCRATCH is 0 after power-on and nothing stores
  it; `featcheck.py` writes 0 again. The firmware reads it only where the image has CIC2. A new write to ACQ_SHIFT from outside wouldn't do: the firmware would go on scaling the words as CIC2's.

`test_gw_hires`, on the core with the firmware's own setups, against the mean forced as above:

| | Mean | CIC2 |
|---|---|---|
| False signal at 0.9 of the stored rate, 20 us/div, 1 channel (5 samples a value) | 18.8 dB (by the formula 18.8) | 37.4 dB (37.5) |
| at 1.1 | 20.2 dB (20.3) | 40.1 dB (40.5) |
| at 1.75 | 16.0 dB (16.0) | 31.7 dB (32.0) |
| True signal at a tenth of the stored rate | -0.1 dB | -0.3 dB |
| Noise of 23.4 counts RMS, 13 / 50 / 250 samples a value | 6.46 / 3.25 / 1.46 | 5.26 / 2.71 / 1.20 |
| An edge's place, 3 / 25 samples a value, clocks of 8 ns after the trigger | -1.0 / -12.0 | 0.0 / 0.0 |

Levels from -128 to 127 counts read as in Sample mode in the record, the readings and the trace (10 and 100 us/div, one channel and two; the rails also rolling at 500 ms to 2 s/div).

## On the scope

An HDS242S with image `88F7B640`, 2026-12-25, `tools/featcheck.py --only hires`, Gen Out to CH1, 1 ms/div (500 kS/s stored, 250 samples a value):

| | CIC2 | Reckoned | Mean | Reckoned |
|---|---|---|---|---|
| 385 kHz, a false signal | 22.4 dB weaker | 22.5 | 11.3 | 11.3 |
| 615 kHz | 30.5 dB | 30.7 | 15.3 | 15.3 |
| An edge's place from the trigger | +0.09 us | 0 | -0.87 us | -1.0 |

A 450 kHz sine shows 60 mVpp of false signal where the mean showed 300.
**Small signals:** the measurements' least hysteresis is 1 to 2 counts at 100 us to 1 ms/div (one with the mean), as the design counts 256 a count from 16 samples on. At
50 mV/div a 20 mVpp sine of 1 kHz reads its frequency, period and width every time from 200 us/div, steadier than in Sample; one of 10 mVpp reads `?` in Hi-res throughout, where Sample gives
`?` or wrong values. A later image can pass the real count.
