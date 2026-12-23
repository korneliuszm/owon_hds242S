# Finding the FPGA's pins without a probe

The MCU can't see the FPGA's balls, but the two chips can work out together which ball is on which bus line. State
(2026-12-19): run three times on the owner's HDS242S (stock image V8), all 27 bus lines on the traced balls, no errors
([gateware-bench.md](gateware-bench.md), log 1.10).

| Part | Where |
|---|---|
| Mapping gateware | `gateware/pinmap/rtl/` |
| The MCU's half, in the main image | `src/pinmap.c` the procedure, `src/gateware.c` the pins; `:SYSTem:GATEware:MAP?` runs it |
| Ball list | `gateware/pinmap/balls.py` |
| All checks, and the bitstream | `python3 gateware/pinmap/run.py [--td \| --bitstream]`, to `out/pinmap/pinmap.bin` (not in git); needs `out/fabric/stock-levels.csv` (`--levels`) |
| Load it, run it, read the result | `tools/gateware.py write`, `map`; `gateware/pinmap/decode.py` for a stored result |

## How it works

1. **The MCU reads the whole bus once.** If anything but silence or the mapping gateware's ID answers, it stops: to other
   gateware the next step would look like register writes, and stock's registers switch relays.
2. **The MCU sends a code on each line**, all lines of a group at once: first the 16 data lines, then, with the data
   lines released, the 8 address lines, NE, NOE and NWE. The FPGA listens to its 181 free balls in turn and notes which
   ball carries which line. Bits are told apart by their shape, not their length, because the FPGA's internal oscillator
   may be anywhere from 203 to 377 MHz.
3. **A go code on NWE** says the MCU has let go of the data lines. Only if all 27 lines are found does the FPGA answer
   from then on, on the data balls it found, while NE and NOE are both low.
4. **The MCU reads the list over the bus**, checks every address and data line through it, counts the traffic on every
   ball, and measures its own bus timing at the firmware's speed.

A line that reaches no ball means no answer. A data line on a ball that can't be driven, or one that doesn't reach the
MCU, shows as a missing bit; the list comes through all the same, each number being sent twice in a word.

## What it gives

| Wanted | Found |
|---|---|
| Order of the 27 bus lines | yes |
| The 10 MHz clock's ball (X1) and frequency | yes |
| Length of NE, NOE and NWE at the firmware's speed | yes; the gap between accesses only as a sum with the program's own pauses |
| Other balls with traffic | yes, below about 25 MHz; faster signals fold down |
| Order of the 16 ADC bits | **no**: the ADC gives data only when the FPGA clocks it, and this gateware drives nothing but the data bus. The order traced from stock's image is in [gateware-tracing.md](gateware-tracing.md) |
| Panel, DAC, front end, backlight, buzzer | no: they are the FPGA's outputs; traced in [gateware-tracing.md](gateware-tracing.md) |

## Why nothing should get hurt

- Every ball is an input with the weak pull of the level stock's gateware gives it (owner, 2026-12-18), from
  `out/fabric/stock-levels.csv` (`tools/re/fabric/stocklevels.py`, as stage 2's image): a ball stock holds low a
  pull-down, one it holds high or reads a pull-up, one it doesn't use the pull-up it has under stock. The 27 likely bus
  balls must be pulled up (stock's, and the MCU's first read takes all ones for silence), or `run.py` refuses. M14
  (DOUT), which stock drives and the map leaves out, gets a port of its own for its pull. Only the 27 likely bus balls
  have a driver.
- The MCU never drives a data line while NE and NOE are low, and the FPGA never drives one otherwise: either rule alone
  prevents a clash. The simulation counts every violation.
- The FPGA forgets the lines after about 0.2 s without an access.
- The MCU's half writes no flash; power hold and watchdog go on as always. It refuses when stock's gateware or ours runs.
- The bitstream read back with `tools/re/fpgaio.py` (by `run.py --bitstream` itself, which keeps no image that fails):
  27 balls can be driven, the likely bus balls; every other ball is an input with the pull the pin file asks for, and
  TD's pad report says the same.

- **It doesn't stay:** 46 to 84 s after the last code, or after power-on if none comes, it loads the golden image.

The parts stock drives (relays, panel, backlight, generator) see meanwhile only weak pulls to the levels stock's
gateware gives them (58 of its 65 outputs low), not the pull-ups all balls have while the FPGA loads. Until 2026-12-18
this gateware pulled every ball up, a level stock gives those 58 only while configuring. A weak pull is still not a
driven level, so rule 5 of [gateware-bench.md](gateware-bench.md) applies.

## Simulated

`run.py` runs the real MCU code against the real gateware (Verilator) on made-up boards with random wiring, clocks and
noise: the oscillator at both limits, two balls on one line, a data line on an unexpected ball, a dead data line, a
missing line, the MCU starting over, slow MCU code, a reload, ordinary firmware on this gateware, and other gateware under
this program, and nobody mapping at all. The simulated board holds each quiet ball at its pull, as the pin file gives it. TD places and routes it in 2,717 LUTs
and 1,015 registers, with 0.74 ns to spare at the fastest oscillator.

## Running it

[gateware.md](gateware.md#when-the-hardware-arrives), steps 9 to 11. Over USB, with stock's image kept in the golden slot
and its way back proven first. The screen stays dark while this gateware runs. It loads the primary or golden image again on
command (registers `10`, the address, and `11`, the key `B007`), so stock comes back without the power key.
