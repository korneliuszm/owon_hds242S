# Custom gateware for the EG4X20

Status: plan, 2026-12-16. FreeHDS runs on Owon's bitstream (see [internals.md](internals.md)); this is how to replace
it with our own gateware. Nothing here has been tried on the scope yet. Owner decisions (2026-12-16): the gateware need
not be register-compatible with Owon's, and the FPGA's SPI1 flash may be written for testing once restoring stock is
proven (AGENTS.md). What an own design could offer (depth, triggers, modes, generator) and what it can't:
[gateware-capabilities.md](gateware-capabilities.md). First thoughts on its structure:
[gateware-design.md](gateware-design.md).

## What is already known

- **FPGA:** Anlogic EG4X20BG256 (EAGLE 20K: 19,600 LUTs, 1088 Kbit BRAM, 193 user I/O), 10.000 MHz oscillator
  beside it ([hardware/README.md](hardware/README.md)). It boots from its own 2 MB SPI flash (SPI1, CS PB12,
  GD25Q16, JEDEC `C8 40 15`): bitstream at flash offset `0x20` after `FF` padding (sync `CC 55 AA 33`, 726 KB,
  ends `0xB5425`), IDCODE `0x00014C35`, 8-bit IR.
- **Backup:** `out/firmware/fpgaflash.bin`, SHA-256 `1dc9e1ec…` ([hardware/README.md](hardware/README.md)); it is
  not in this clone. Recovery source: section 0 of `out/firmware/upp/HDS272S_1_V8.8.2_a766b6cb3d.upp` is the same
  image ([models.md](models.md)); stock's bootloader chip-erases and page-programs the SPI1 flash from it
  ([install-recovery.md](install-recovery.md)).
- **MCU interface:** 256 16-bit registers on EXMC (16-bit async bus, 8 address lines,
  `0x60000000 + (index << 17)`). Register map and sequences: [re/fpga-registers.md](re/fpga-registers.md). The
  boot-critical subset for FreeHDS is `49` = 1 (ready), `01`/`02` (LCD frame stream, 19,200 half-words, 4 bpp),
  `03` (layers), `C0`-`CD` (palette), `AD` (backlight), `AB` (buzzer), `FC` (panel driver serial bridge), `F8`,
  `B8`, `90`.
- **What the FPGA does:** ADC capture (MXT2088 dual 8-bit at 125 MS/s each, 250 MS/s interleaved), trigger, record
  memory (4K/8K), window resampler and readout, measurements/counters, reference waveforms, DDS generator
  (MS9714 14-bit 125 MS/s DAC), LCD panel drive and palette expansion, front-end DACs (`50`/`51`, `59`/`5A`,
  `54`/`56`/`5B`), trigger/measurement comparator levels, likely the 1 kHz probe-compensation square.
- **JTAG:** header CO6 works with a J-Link (IDCODE read, 8-bit IR). openFPGALoader has an Anlogic EAGLE programmer
  (EG4S20/D20, `anlogicCable`) with IR instructions `06` IDCODE, `01` REFRESH, `30` JTAG_PROGRAM, `3B` CFG_IN,
  `3D` JTAG_START, `39` SPI_PROGRAM; EG4X20's IDCODE `0x00014C35` is not in its part table yet.

## Toolchain

| Step | Tool | State |
|---|---|---|
| Synthesis | Yosys 0.71 `synth_anlogic` (in `SDKs/oss-cad-suite`) | Works: EAGLE LUT/ALU/BRAM/LUTRAM/DDR/PLL cells, EDIF for TD or JSON |
| Place & route, bitstream | Anlogic Tang Dynasty (TD) | Required: no open-source P&R for EAGLE exists (nextpnr-himbaechel has gowin/gatemate/machxo2/ng-ultra/xilinx; Project Tang documents the bitstream and has `libtang` for EG4X20BG256, but no complete flow). TD 2026.2 SP1 for Linux x86-64 works headless (2026-12-16): the licence goes in the install's `license/` (no host lock); on Ubuntu 26.04 it also needs `libxcb-glx0 libgl1 libgtk2.0-0t64 libxcb-util1` from apt, even in batch mode. The build host is the owner's and not described here. Batch: `bin/td.sh -b build.tcl -log build.log` with `import_device eagle_20.db -package EG4X20BG256`, `read_hdl`, `read_adc`, `read_sdc`, `optimize_rtl`, `optimize_gate`, `legalize_phy_inst`, `place`, `route`, `bitgen -bit x.bit -bin x.bin` (SWUG105 section 3.2). A test counter built in 2.5 s; `.bit` is ASCII, `.bin` is the flash image (`FF` to `0x20`, sync `CC 55 AA 33`, IDCODE `00014C35`, as stock's). |
| Pin constraints | TD `.adc` file (port to BGA ball) | `set_pin_assignment { clk } { LOCATION = R7; IOSTANDARD = LVCMOS33; }`. Ball names: `vendor/DS300_Eagle_Datasheet_en.pdf` section 4.3 (p.106; configuration modes and PLL too). Which ball reaches which part is the open question (below) |
| Dev loading | JTAG SRAM through openFPGALoader | Volatile: power cycle restores Owon's bitstream. Add EG4X20 to the part table (or `--fpga-part`); the Anlogic `.bit` MEM_MODE path is REFRESH → JTAG_PROGRAM → CFG_IN → JTAG_START, no flash write |
| Permanent loading | The gateware store (below): MCU SPI1 to the config flash (PB12-15), as stock's section 0 | `tools/re/spiflash.py` reads `spi1` only today; needs a write/verify path, then the stock image written back and verified before anything of ours (AGENTS.md) |

## Gateware store: loading without JTAG

JTAG on this board is awkward (case open, header CO6), so the everyday path is the firmware writing the FPGA's flash,
with Owon's image kept as a fallback the FPGA picks by itself. Proposal, nothing built yet:

- **Dual boot** (DS300 section 2.8.10, for flashes over 12 Mbit; ours is 16): the FPGA loads the primary image from
  `0x000000`; if that load fails (bad CRC, half-written image) it loads the golden image at `0xD0000` instead.
  Stock's image (726 KB, now at `0x20`) fits either slot, and the golden one ends at about `0x185500`, inside the 2 MB.
  TD's BitWizard merges a primary and a golden image ("Merge Dual boot", SWUG110 section 4.3.4); whether the EG4X20
  needs dual-boot options set in the primary at bitgen time is still open.
- **Layout:** golden = Owon's image, copied once from its current place on the chip after its SHA-256 matches the
  dump, then never written again by the firmware. Primary = ours, at most `0xC0000` (bitgen's compression shrinks it).
- **Switching without a power cycle:** multi boot (DS300 section 2.8.11) lets a running design pull `rebootn` low
  (at least 2.5 us) to reload from a chosen address. Our gateware gets a register for it, so the firmware can drop to
  golden or try another image. Stock's design has no known such register, and no MCU line to `PROGRAMN` (ball H5)
  was found (`re/firmware-analysis.md`), so going from stock to ours takes one power cycle. Probe H5: a GPIO there
  would allow a reload at any time.
- **Updates over USB or BLE:** `tools/oscupdate.py` sends the image to the main image, which stages it in the data
  flash, checks it whole (length, CRC, sync word), then erases and programs the primary range and verifies it by
  reading back. A failed write leaves a primary that does not load, so the FPGA boots golden and FreeHDS keeps
  running. The staging area (about 1 MB) would be the unused `0x100000`-`0x1FFFFF` of the data flash, which the owner
  gave to the logs: needs the owner and an entry in `dataflash_policy.c`. The decode log took `0x170000`-`0x1FFFFF` (2026-12-20),
  leaving `0x100000`-`0x16FFFF` (448 KB).
- **The firmware tells which gateware runs** from an ID register in ours (stock reads differently at that index) and
  drives either one, so a fallback to golden still gives a working scope.
- **Our gateware leaves the configuration balls alone** (the SPI1 lines, PROGRAMN, INITN, DONE): stock's app reads the
  flash with the FPGA running, so the MCU can only rewrite it while the design keeps those balls undriven.
- **Return to stock** writes the whole 2 MB dump back: stock's CRC check covers the first `0x177000` bytes of this
  flash ([install-recovery.md](install-recovery.md), check 3).

## Pinout: the main unknown

The board has no schematic, so map each net before writing constraints:

- **MCU EXMC bus** (16 data, 8 address, NOE/NWE/NE0): MCU pins are known, so continuity from the MCU to vias near
  U3 gives the FPGA balls.
- **ADC** MXT2088 (2 × 8 data + clock), **DAC** MS9714 (14 data + clock), **LCD** connector, config flash, 10 MHz
  oscillator, JTAG header, probe-compensation output, front-end DACs and relays.
- Methods: continuity/probing from the peripheral pins to vias/balls; parse Owon's bitstream's I/O configuration
  with TD/`libtang` to see which balls are used; toggle known stock functions through registers (`AD` backlight,
  `AB` buzzer, probe comp, generator) and probe; then a probe bitstream that drives a pattern on all balls.

## Phases

0. **Safety and toolchain.** Verify `fpgaflash.bin` (and section 0 of the HDS272S V8.8.2 package against it); add a
   write/verify path to `tools/re/spiflash.py` and prove writing the original image back before loading anything
   custom; get TD running (done: see Toolchain); add EG4X20 to openFPGALoader as the escape route; prove dual boot
   with a trivial primary over stock as golden, and loading it, on a known pin.
1. **Pin map** (above).
2. **Minimal gateware.** EXMC register slave with an ID register and the `rebootn` register, ready flag, LCD frame
   stream, palette, backlight, panel init (`FC`), buzzer. FreeHDS boots on it and draws frames on the panel. Owon's
   register map is the reference, not a constraint.
3. **Acquisition.** ADC capture (125/250 MS/s), trigger with hysteresis, record BRAM, window resampler and
   readout stream. The scope trace appears and `WAV:DATA?` works.
4. **Measurements and generator.** Counters/comparators, min/max/RMS/average/period/pulse/rise/fall, reference
   waveforms, DDS table and square/ramp/pulse modes, front-end DACs.
5. **Then extend:** deeper memory, hardware FFT, better trigger, with firmware changes.

## Decisions

- Register compatibility with Owon's gateware: not required (owner, 2026-12-16); FreeHDS drives both while stock is
  the golden image.
- FPGA-flash writes: allowed for testing once restoring stock is proven (owner, 2026-12-16; AGENTS.md).
- Still open: the staging area in the data flash (above).
