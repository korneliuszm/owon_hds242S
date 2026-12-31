# Custom gateware for the EG4X20

Status: released in 0.21.0 (2026-12-21; developed on branch `gateware`, deleted after 0.21.1). The design passed its seven bench stages on an HDS242S
([gateware-bench.md](gateware-bench.md), the log); what no scope has run yet is listed in [gateware-plan.md](gateware-plan.md)
"Open after the bench stages". Built: [gateware-design.md](gateware-design.md#built-so-far), from stock's use of every ball
([gateware-tracing.md](gateware-tracing.md)). Released FreeHDS runs on Owon's bitstream (see [internals.md](internals.md)). Owner decisions (2026-12-16): the gateware need
not be register-compatible with Owon's, and the FPGA's SPI1 flash may be written for testing once restoring stock is
proven (AGENTS.md). What an own design could offer (depth, triggers, modes, generator) and what it can't:
[gateware-capabilities.md](gateware-capabilities.md). Its structure: [gateware-design.md](gateware-design.md); its
registers: [gateware-registers.md](gateware-registers.md).

![Our gateware against Owon's](images/gateware-vs-stock.svg)

## For users: installing our FPGA image

From the first release that carries it, the image is a file of the GitHub release (`freehds-fpga-<version>.fpga`), beside `app.bin`.
Send both with `python tools/oscupdate.py app.bin freehds-fpga-<version>.fpga` (or with the browser flasher): the firmware keeps the
image in the scope's data flash and installs it into the FPGA's flash by itself, Owon's staying as the fallback. Leave the scope on
until it says it is done. The first time, from Owon's design, it then asks you to switch it off and on (Owon's design can't load another);
later images it loads by itself. **Tested on an HDS242S only: the HDS25S is untested under it**, where the
ADC clock's timing and the relays' click may differ. Back to Owon's: Settings > System > FPGA image > Restore Stock, and always
before installing FreeHDS 0.19.0 or older.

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
| Pin constraints | TD `.adc` file (port to BGA ball) | `set_pin_assignment { clk } { LOCATION = R7; IOSTANDARD = LVCMOS33; }`. Ball names: `vendor/DS300_Eagle_Datasheet_en.pdf` section 4.3 (p.106; configuration modes and PLL too). Which ball reaches which part: "Pinout" below |
| Dev loading | JTAG SRAM through openFPGALoader | Volatile: power cycle restores Owon's bitstream. Add EG4X20 to the part table (or `--fpga-part`); the Anlogic `.bit` MEM_MODE path is REFRESH → JTAG_PROGRAM → CFG_IN → JTAG_START, no flash write |
| Permanent loading | The gateware store (below): MCU SPI1 to the config flash (PB12-15), as stock's section 0 | Run on an HDS242S (2026-12-19): `keep`, the golden fallback, `prove`, a write of ours and `restore`; the stock image is written back and verified before anything of ours (AGENTS.md) |

## Gateware store: loading without JTAG

The firmware writes the FPGA's flash itself, over USB or BLE, and keeps Owon's image as a fallback. Built and tested on
a simulated chip on 2026-12-17 (`src/fpgaflash.c`, `src/gateware.c`, `tools/gateware.py`, commands in
[scpi.md](scpi.md#gateware)); run on an HDS242S over USB on 2026-12-19 ([gateware-bench.md](gateware-bench.md), log 1.4 to 1.11).

| Slot | Flash | Holds | Written by |
|---|---|---|---|
| Primary | `0x000000`-`0x0BFFFF` | what the FPGA loads: stock's image now, ours later | an image from the host, or the golden copy |
| Golden | `0x0D0000`-`0x18FFFF` | stock's image, loaded when the primary is not valid | once, as a copy of the primary (`keep`) |

- **Dual boot** (DS300 section 2.8.10, for flashes over 12 Mbit; ours is 16) makes the FPGA fall back on golden. *Likely*
  without any option in the primary image; `gateware.py test-golden` finds out.
- **Golden is safe from mistakes:** `keep` runs only if the primary has the CRC of the SWD backup, and stops if the slot
  holds another image, or the backup shows anything else there. Nothing a host sends can go there.
- **Nothing is written while golden is no image:** the firmware checks its CRC and that it starts as an EG4X20 image does.
- **A write cut short leaves no valid primary:** the first sector is erased first and programmed last, the 128 bytes with
  the sync word as the very last command, and a wrong CRC at the end erases it again. No staging area is needed, as golden and the backup are both there.
- **`write` reads an image's balls first** (`fpgaio.py`) and refuses one that can drive any but the 16 data and 11 other bus balls.
  Our full gateware gets its list with `pins.adc`.
- **The scope does not need the FPGA for USB:** every wait for it in the loader and the main image has a time limit (found
  by reading the code, not tried). So with a bad image in both slots the screen stays dark, but after about 6 s the
  scope answers over USB and `write` or `restore` works. Owon's bootloader waits for the FPGA without limit only in its
  install mode.
- **Reload without switching off:** our gateware and the mapping gateware load either slot on command
  (`gateware.py reload [golden]`), then the firmware starts over. The scope leaves USB for that without answering, so a
  lost link right after the command is normal; the tool finds the scope again (25 s at most), checks that it started over
  (its uptime) and what runs: `golden` must end as `stock`, the primary as the image it holds. Anything else, a refusal or
  an error before the command arrived is `FAIL`, exit 1. **Stock's can't**, and no MCU line to `PROGRAMN` (ball T2) is
  known, so going from stock to ours takes one press of the power key.
- **The firmware tells which gateware runs** from READY and the ID registers (`:SYSTem:GATEware:INFO?`).
- **Our gateware leaves the configuration balls alone** (the SPI1 lines, PROGRAMN, INITN, DONE), as the MCU can only reach
  the flash while the design keeps them undriven. The firmware holds its pins only during a job.
- **Back to stock's whole firmware:** stock's app takes a CRC over the first `0x177000` bytes of this flash, which the
  golden copy changes; it shows it in About and compares it with nothing, as far as known
  ([install-recovery.md](install-recovery.md)).

### When the hardware arrives

The probe is needed once, for steps 1 and 2. Everything after that is over USB. The runbook for the bench, with every
command, its expected output, the stop conditions and the measurements around these steps:
[gateware-bench.md](gateware-bench.md) (stage 1, and stages 2 to 7).

| # | Do | Expect |
|---|---|---|
| 1 | Scope on, probe wired ([hardware/README.md](hardware/README.md)): `python3 tools/re/backup.py` | `PASS` after about 15 minutes. Copy the folder to a second place |
| 2 | `python3 tools/re/mcuflash.py write-app build/install.bin` (or the browser flasher), then the probe off | FreeHDS runs |
| 3 | `python3 tools/re/fpgaio.py out/backup/<id>/fpgaflash.bin` | the traced balls and directions (`gateware/constraints/balls.csv`; `tools/gw_bench.py image` compares). **If not, stop**: the mapping gateware is built for those. Then `python3 tools/re/fabric/trace.py out/backup/<id>/fpgaflash.bin out/fabric/fabric-map.json` (20 s): the same table as [gateware-tracing.md](gateware-tracing.md#the-balls)'s. **A ball that differs: stop**, its package changes first |
| 4 | `python tools/gateware.py status` | flash `C84015`, gateware `stock`, primary is the backup's image |
| 5 | `python tools/gateware.py keep` | the golden copy is made |
| 6 | JTAG cable on the board's header, `openFPGALoader --detect` | the IDCODE `00014C35`: the rescue below is ready |
| 7 | `python tools/gateware.py test-golden`, then off and on, then `status` | `stock`: the fallback works. `none`: it doesn't, but the scope answers. Either way `restore`, then off and on: as before |
| 8 | `python tools/gateware.py prove`, then off and on | the scope works as before |
| 9 | `python tools/gateware.py write out/pinmap/pinmap.bin` (made by `gateware/pinmap/run.py --bitstream`, which needs `out/fabric/stock-levels.csv`), then off and on, reading the supply current | dark screen, `status` says `none`. **More current than with stock: off at once**, then `restore`. Map within 45 s: after that it loads stock's image again by itself |
| 10 | `python tools/gateware.py map` | the 27 bus lines, on the balls [gateware-tracing.md](gateware-tracing.md#the-balls) gives |
| 11 | `python tools/gateware.py restore`, then off and on | stock's gateware again |

**Why `test-golden` comes before `prove`:** two things nobody has tried decide whether a write cut short can be put right: that the
FPGA falls back on golden, and that it leaves the flash's pins alone when it finds no image. They are tried on purpose,
with the rescue at hand, before any write that could be cut short by accident.

**If the screen stays dark and `restore` fails** because the FPGA holds the flash's pins: load the mapping design into the FPGA's
RAM over JTAG (`openFPGALoader`, `out/pinmap/pinmap.bit`; nothing is written to flash; its part table needs the EG4X20, untried). It leaves
those pins alone, so `restore` over USB works within its 45 s.

## Install from the scope

The firmware installs our gateware by itself (owner, 2026-12-19: part of the firmware, in its slow flash). Built and tested on
two simulated chips; run on an HDS242S on 2026-12-20, the restore too. The image (638 KB, 293 KB at best packed) doesn't fit the main image's free flash, so it
waits in the data flash:

| Step | Where | What |
|---|---|---|
| 1 | build host | `python tools/gateware.py pack IMAGE.bin fpga.bin --build <ID>`: the proof of what the image can drive, then a 64-byte header (length, CRC, BUILD, VERSION) and the image. With `gw_build.py`'s `summary.json` beside the image (or `IMAGE.json`) an ID other than the build's is refused |
| 2 | any computer, USB or BLE | `python tools/oscupdate.py [--ble] [app.bin] fpga.bin` (the firmware first, if given; both must be for the same register map), or over USB from the browser flasher's Update over USB, which does the same and shows the install that follows, except that after Restore Stock it sends the image only when asked ([web-flasher.md](web-flasher.md)): into the data flash, `0x100000`-`0x1C4FFF` (`src/gwstore.c`), if stock's FAT allows it (below). Nothing is written to the FPGA |
| 3 | the scope alone | by itself ([below](#by-itself)), or Settings > System > FPGA image > Install, and a question (`src/gwinstall.c`, `gateware_ui.c`; over SCPI `:SYST:GATE:INST FREE`) |
| 4 | the scope | switched off and on: stock's gateware can't load another image. From ours, "Load now" does it |

Back to stock: the same dialog, Restore, from the golden copy; no computer, no stored image needed.

What an install does, in order, each step only if the one before was good:

1. Sums the stored image. A wrong CRC: the header is erased and nothing is written to the FPGA's flash.
2. Sums golden. If it isn't stock's, the primary slot must be: then it is copied to golden and compared. Stock's image is known by the
   CRC-32 of its slot (`GWI_STOCK_CRC`: V8, the same on the owner's HDS25S and HDS242S; `tools/gateware.py check-crc` compares it with a backup file); any other image is refused.
3. **On a unit's first install, proves the way back** (AGENTS.md's rule, as `gateware.py prove`): stock's image is written to the
   primary slot from golden, every sector erased and programmed although it was equal (`ff_prove`), compared, and its CRC checked
   against `GWI_STOCK_CRC`, which stands for the verified backup. Then a mark goes into the data flash (`GWS_PROVEN`, with that CRC)
   and later installs skip this. No mark, a damaged one or a golden copy made anew: proven again. If the proof fails, it stops
   there: nothing of ours is written, the primary slot holds no startable image unless it is stock's, golden is whole, and the box says
   "Proof failed, stock still runs".
4. The same image is in the primary slot already: done. Else the slot is written by `fpgaflash.c`'s rules above and its CRC checked.

It refuses a model `model.c` doesn't know, the generator switched on, under 3750 mV without USB, and an image for another register map.
Nothing cancels it; switching off at any point leaves stock's image whole in a slot and no half image that the FPGA could take, and the same install
run again ends well (`test_gwinstall` cuts the power in both flashes, also in the second try).

**Stock's files.** Before `STORe:BEGin` erases anything, `src/stockfat.c` reads stock's FAT (and never writes it), each time: the
partition table, the boot sector, then the entry of every cluster that touches `0x100000`-`0x1FFFFF`. One that isn't free (a file,
a bad or reserved cluster): refused, "stock's files lie where the image goes", and an image stored earlier stays. Without a FAT12 or FAT16 volume
that makes sense, nothing says whether old bytes there are somebody's files, so the image is taken only if the whole
range is blank; a mark (`GWS_AREA`) then records that the area is ours, or the next image would find our own bytes and be refused.
Otherwise: "no FAT volume of stock's found, and the image's place isn't empty". The reader was tested on volumes made after the
description in [internals.md](internals.md#meter-log-and-waveform-records), not yet on a unit's own.

### By itself

Owner, 2026-12-19: "If there are two slots - we should install ours automatically as opposed to having a user do this." So
`src/gwauto.c` runs the install above without a question:

- **When:** 10 s after a start, or 3 s after an image was stored, if the image is for this firmware's register map and its CRC
  differs from the primary slot's. The same checks, refusals and proof apply; a save, Self calibration, Auto Setup, a reply or an
  open box is waited for.
- **A refusal that can pass** (generator on, battery low) is looked at again every 2 s. **A lasting one** (model, another register
  map, no known stock image, a failed proof) is said once for that image, not at every start.
- **Meanwhile** the scope works as usual: the FPGA's flash has pins of its own, and a step takes a few ms of the main loop.
  A notice stays up saying how far it is and to leave the scope on (other notices first); a cut is safe, the next start goes on. The generator may be switched on meanwhile.
- **Then**, from ours: the new image is loaded and the firmware starts over at once, its settings saved (owner, 2026-12-21; 0.21.0 waited for 10 s without a key or a command,
  output off, not on the meter screen, the scope running), once no save or meter log is in progress. From
  stock's, which can't load another image: "Switch off and on to finish".
- **A lasting choice for what is there:** Restore Stock (menu or `INST STOC`), `:SYST:GATE:AUTO OFF`, and every write by a host
  (`KEEP`, `REStore`, `BEGin`: `tools/gateware.py`). It is a mark in the data flash (`gws_choose`, sector `0x1C4000`), not a setting: written when the command returns, before the FPGA's flash is
  touched, and left alone by Restore defaults and by a firmware that refuses the settings. It ends with
  Install, `AUTO ON`, or an image stored with another CRC, so `oscupdate.py` and the browser flasher send none while it stands, unless told to (`--anyway`; Install our FPGA image anyway). A mark that can't be read counts as a choice: "Choice unreadable: System menu".
- **No loop:** an install is counted in the data flash before it starts, 3 for an image. When the image is in the primary slot but the FPGA runs something else after
  the scope was switched on, it took golden: "FPGA didn't take the new image", said once, and the menu decides. Switched on is told by
  the reset flags (`PORRSTF`), *likely* left as they are by Owon's bootloader; if not, it says "Switch off and on to finish" instead, and installs nothing either.
- **The way back from a dark screen:** an image that configures the FPGA but answers nothing leaves no golden fallback and no menu. So after every
  power-on the firmware asks every 0.5 s whether anything is on the bus (READY, or our ID). If nothing has answered ten times in a row, 10 s after
  the start, and the primary slot holds the stored image (by its CRC, for this register map), it puts stock's back by itself and holds. The
  screen stays dark until the scope is switched off and on; allow a minute or two. Then: "New FPGA image did not start", and only the menu tries that image
  again. It doesn't happen after a start of the firmware alone, for an image of another map, or while one answers now and then. With a computer:
  `python tools/oscupdate.py [--ble] --fpga-stock`.
- **A transfer cut short** fails after 60 s without a piece, so that it doesn't hold up an install. The loader may be asked for during an install: it
  stops there, as at a power cut, and goes on at the next start. A reload waits for it.

**Before going back to FreeHDS 0.19.0 or older, Restore Stock first.** Those versions know only stock's FPGA design: with ours in the
FPGA they show no trace and drive no generator, and offer no Restore Stock. Updating to a newer FreeHDS again brings everything back.
Restore Stock now also says when its choice couldn't be kept ("Stock not kept after power-off"): our image may then come back after a power-off.

Limits: the proof shows that stock's image can be written back, not that the FPGA falls back on golden: that was seen on the
HDS242S alone. Units on firmware older than V8 hold another stock image
and are refused.

## Pinout: traced, not confirmed

The board has no schematic. **What stock's V8 image does with every ball is traced:
[gateware-tracing.md](gateware-tracing.md).** It still has to be confirmed on this unit before a pin file exists:

- **MCU EXMC bus** (16 data, 8 address, NOE/NWE/NE0): MCU pins are known, so continuity from the MCU to vias near
  U3 gives the FPGA balls.
- **ADC** MXT2088 (2 × 8 data + clock), **DAC** MS9714 (14 data + clock), **LCD** connector, config flash, 10 MHz
  oscillator, JTAG header, probe-compensation output, front-end DACs and relays.
- **Stock's I/O table, offline:** `tools/re/fpgaio.py <image> --csv` lists the balls a bitstream uses with direction,
  standard, pull, PCI clamp and registers. On random TD designs not used to build its database every one of these was
  right (144 designs; the clamp on 12); settings that give the same bits are all listed. Keep its output out of git.
  Run on ten of Owon's images, from the packages of V1.7.0 to V6.1.0 (github.com/fuho/owon_hds200, 2026-12-17), it
  reads every ball. The V8 image of the owner's scopes, read on
  2026-12-19, uses the same balls the same way. The bus, ADC and
  clock balls are the same in all seven older 242/272 images too. Everything is 3.3 V. In V8 as in V6.1.0, 113 balls are used:

  | Balls | Likely | Why |
  |---|---|---|
  | 16 in/out, banks 2 and 3 | MCU data | the only two-way balls; the same ones in the 100 MHz models' images |
  | 11 plain inputs among them | 8 address lines, NE, NOE, NWE | the count fits; same balls in the 100 MHz models |
  | 16 DDR inputs, banks 5 and 6 | ADC, 2 x 8 bits | the count; the 100 MHz models, with another ADC, have differential pairs instead |
  | T7, a clock pin | 10 MHz oscillator | the only plain input on a clock pin |
  | 3 DDR outputs | clocks to the ADC and the DAC | how a clock is sent out |
  | 4 configuration balls as inputs | SPI1 flash | TD's names; stock leaves them undriven |
  | 62 other outputs | panel, DAC data, front end, backlight, buzzer | told apart by tracing |

  Drive none before it is confirmed on the board.
- **A photo of the board agrees** (owner, 2026-12-17; seen from above, ball A1 at the top left): the ADC (U10) faces the
  side of the likely ADC balls, columns 1-3; X1 (marked 10.000 MHz) and the configuration flash (U5, GD25Q16E) sit at the
  bottom edge, where T7 and the flash balls are; rows of 22 ohm arrays face the side of the MCU's and other outputs' balls.
- **Without a probe: the MCU and the FPGA find the bus pins together**, [gateware-pinmap.md](gateware-pinmap.md): built and
  simulated, and run on an HDS242S (2026-12-19): all 27 bus lines are on the traced balls. The ADC's bits and the
  outputs still rest on the trace.
- **A second check: JTAG SAMPLE while stock runs** and the MCU writes known patterns, untried. TD ships no BSDL file but writes
  one (`import_device eagle_20.db -package EG4X20BG256`, then `gen_bsdl`; a vendor file, not for git). Only SAMPLE leaves
  the pins alone: never EXTEST, INTEST, CLAMP, HIGHZ, PROG_EFUSE or SPI_PROGRAM.
- Then continuity and probing from the peripheral pins to vias and balls; known stock functions toggled through registers
  (`AD` backlight, `AB` buzzer, probe comp, generator) and probed. A bitstream of ours that drives balls comes last, and
  only on balls known to be free.

## Plan

The work, its order and the stages on the scope: [gateware-plan.md](gateware-plan.md) (2026-12-17; it replaced the phases here).
How to run those stages at the bench: [gateware-bench.md](gateware-bench.md).

## Decisions

- Register compatibility with Owon's gateware: not required (owner, 2026-12-16); FreeHDS drives both while stock is
  the golden image.
- FPGA-flash writes: allowed for testing once restoring stock is proven (owner, 2026-12-16; AGENTS.md).
- One backup over SWD, then all work over USB (owner, 2026-12-17). No staging area in the data flash for
  `gateware.py write`: golden replaces it. The scope's own install has one (owner, 2026-12-19, above).
- A bitstream of the mapping gateware from *likely* pins: agreed (owner, 2026-12-17).
