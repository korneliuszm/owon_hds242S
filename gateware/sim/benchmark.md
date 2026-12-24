# Simulation run times

Reference times for `gateware/sim/run.py`, to compare machines. Measured 2026-12-18 on the owner's build host.

## Reference machine

- Intel Core Ultra 7 256V: 8 cores, one thread per core, up to 4.8 GHz
- 14 GB RAM, Ubuntu (Linux 7.0)
- OSS CAD Suite in `~/Projects/SDKs/oss-cad-suite` (Icarus Verilog, Verilator 5.055)
- Other work, a TD place and route among it, was running beside the per-test runs, so an idle machine is a little faster

## Times

Each test alone, seconds. Verilator "compile included" builds the bench first; "already compiled" reuses the build in
`build/gateware-sim/verilator/`.

| Test | Icarus | Verilator, compile included | Verilator, already compiled |
|---|---:|---:|---:|
| panel | 504 | 21 | 17 |
| frame | 172 | 7 | 2.5 |
| trace | 169 | 7 | 3.6 |
| top | 147 | 6.5 | 2.5 |
| acq | 99 | 16 | 8 |
| count, capture, front | 54-66 | 5.5-7 | 1.3-1.9 |
| bus (always on Icarus) | 47 | - | - |
| margin | 32 | 4.4 | 0.4 |
| rdq, adc, flip, vertical | 1-12 | 3.5-6 | 0.1-0.3 |
| **Whole suite, lint included** | **748** | **126** | **70** |

Later the same day the measurements came in (package D): `trace` grew to 310 s under Icarus (4.7 s built under
Verilator), the new `freq` takes 89 s (1.4 s), and the whole suite 771 s under Icarus (TD ran beside part of it) and
60 s under Verilator with its builds reused ([development.md](../../docs/development.md#gateware)). Compare against
the commit the times were taken at.

The whole suite with `--sim verilator`, gen included and most builds reused, on an otherwise idle moment: **45.8 s**
wall clock, 5 min 9 s of CPU over the cores.

## How to compare

From the repository's root, with OSS CAD Suite installed (set `OSS_CAD_SUITE` to its folder if it
is not in `SDKs/oss-cad-suite` beside the `Repos` folder):

1. Note the machine: `lscpu | grep -E "Model name|^CPU\(s\)|Thread"` and `free -g`.
2. The whole suite under Verilator, twice (the first compiles, the second reuses the builds):
   `time python3 gateware/sim/run.py --sim verilator`
3. The longest test alone under Verilator: `time python3 gateware/sim/run.py --sim verilator panel`
4. The same test under Icarus, which runs on one core, so it compares per-core speed most directly:
   `time python3 gateware/sim/run.py panel`
5. Optionally the whole Icarus suite, which runs its tests in parallel on all cores (about 12.5 minutes here):
   `time python3 gateware/sim/run.py`

Every run must end with `gateware: all passed`. A machine with fewer cores loses more on the whole-suite times than on
single tests.
