# Constraints

- `timing.sdc`: clocks and the bus's pad delays. Real. `timing_bus.sdc` the same for stage 2's `fh_bus_top`, whose
  pin file `gw_build.py --top fh_bus_top` takes from `pins.adc`'s lines for its own ports.
  `timing_bench.sdc` the same for `fh_bench_top`, the later stages': `timing.sdc` without the shut groups' outputs.
- **Stage 2's pulls:** `fh_bus_top` has a port, an input, on every ball of `balls.csv`. Each but the bus's and the
  clock's gets the weak pull of the level stock's gateware gives that ball (`PULLUP` for high, `PULLDOWN` for low,
  stock's own pull for a ball stock reads or leaves floating), from `out/fabric/stock-levels.csv` (made by
  `tools/re/fabric/stocklevels.py`; Owon's levels, so never in git). Without that file the build refuses; it fails
  when TD's pad report or the bitstream read back shows another pull, or when a ball stock holds other than pulled up
  has no port (a ball without one keeps TD's pull-up; owner, 2026-12-18;
  [docs/gateware-bench.md](../../docs/gateware-bench.md) stage 2).
- `balls.csv`: what stock's gateware does with each ball ([docs/gateware-tracing.md](../../docs/gateware-tracing.md)):
  traced; the bus and the clock also confirmed on the board. Its signal names are `fh_top.v`'s port names: `fh_top` has a port, in stock's
  direction, on each of its balls, and `tests/test_gw_pins.py` fails on a ball without one unless its `NO_PORT`
  gives the reason.
- **`pins.adc` is the pin file** (2026-12-19): `balls.csv` with stock's I/O settings, made by `tools/gw_build.py` `pin_file()`;
  `tests/test_gw_pins.py` holds the two together. The bus's 27 balls and the 10 MHz clock are confirmed on the board by the pin
  mapping; the others by the trace of the unit's own image, which the owner accepts as confirmation.
- **A bitstream is written only for a stage's top**: one whose `stage` in `gw_build.py`'s `TOPS` is set, which drives only
  the groups that passed and the one under test. `fh_top` drives everything and gets none. The bitstream must also
  pass `tools/re/fabric/drivers.py`: outputs only on the open groups' balls (its `OPENED`), and the 16 data balls driven only
  while NE and NOE are low, by plain logic of those two balls. `fh_bench_top` takes stage 2's pulls for the shut groups.
- **Any pin file is checked first** (`gw_build.py`, `tests/test_gw_pins.py`): every port on one ball, and only a ball that stock uses
  in that direction for that signal. A wrong pin could drive against the ADC, the MCU or the
  configuration flash. After routing, TD's pad report (and a bitstream read back) must give every ball stock's
  direction, standard, drive and pull, and the pin file every driver stock's slew (`SLEWRATE`: `SLOW`, the ADC's
  clocks and the DAC `FAST`) and drive (`DRIVESTRENGTH = 8`), the bus's data too ([docs/development.md](../../docs/development.md),
  "The image's I/O").
- `pins.adc` never assigns the configuration balls (SPI1's four lines, PROGRAMN, INITN, DONE) or JTAG, and it gives NE, NOE and NWE a pull-up, so an MCU that doesn't
  drive them can't cause accesses.
