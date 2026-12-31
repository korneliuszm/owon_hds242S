# Several FPGA images: plan

**Deferred** (owner, 2026-12-25): a second image frees too little for what it costs. No CAN trigger either (the same day): **the boards should have the same features, whatever their ADC**, so a new one
goes in only where the fullest image takes it too, and the HDS2202S's, at 91 % of the slices with I2C and CIC2, is full. SPI is wanted less still, with two channels only.

Proposed 2026-12-23, nothing built. Today one image of ours holds every feature ([gateware-design.md](gateware-design.md)); this is how a second one would
be stored, switched to and filled, and when it is worth it.

## What the hardware allows

- **The FPGA loads only from its own flash** (GD25Q16, 2 MB, SPI1). The data flash (8 MB, SPI0) hangs on the MCU alone. The MCU can copy an image from it into the
  FPGA's flash, which is how our image is installed today, but can't load the FPGA from it: that takes slave serial mode, set by the MSEL balls, and a
  line to PROGRAMN (DS300 2.8.1, 2.8.4), and no such line from the MCU is known.
- **Two images fit, not three.** One is 716,251 bytes, 2 MB is 2,097,152. TD can't compress for this chip: `bit_convert -compress` answers "Compress cannot
  support current device" (TD 2026.2 SP1, 2026-12-23). The mapping gateware's, with next to no block memory preset, is 626,777, still too long for a third beside golden's address.
- **Loading from either slot takes one register write** in our image (`REBOOT_ADDR`, `REBOOT_KEY`; multi boot). Owon's can't do it: from there it takes the power key.
- **Room:** all 80 memory blocks are taken, 86-89 % of the slices, 74-76 % of the LUTs, 19 of 29 multipliers.

| | FPGA's flash | Data flash | A switch between two of ours |
|---|---|---|---|
| **Today** | ours, Owon's | ours, waiting to be installed | not possible |
| **A. Owon's stays** | ours, Owon's | both of ours | copy, then load: about 30 s (an install's time on the HDS242S), and wears the flash each time |
| **B. Owon's moves** | both of ours | Owon's, and the one being installed | load only: *likely* 0.4 to 2.3 s for the image's 5.7 Mbit at 16 to 2.5 MHz, plus the firmware's start; not measured |

## Should Owon's image move to the data flash?

**Copy it there first; take it out of the FPGA's flash only when a second image is ready** (recommended). A switch of 30 s is no way to choose a trigger, so
several images need B in the end. What B changes:

- **The fallback becomes the other image of ours.** If the primary slot is damaged, the FPGA takes golden by itself, now ours, and the scope works on.
  An update writes one slot at a time and never the one that runs, as the loader's slots.
- **An image that loads but shows nothing** is still repaired by the MCU, which needs no FPGA for USB: `gwauto.c` puts Owon's back, then from the data flash.
- **Restore Stock** takes about 30 s, as now, but rests on the copy in the data flash alone. Not every user has a full backup, and we can't
  give anyone Owon's image. So golden is overwritten only after the copy was read back with `GWI_STOCK_CRC` and has once been written to the primary slot and started.
- **Firmware 0.20.0 to 0.24.0 knows only Owon's image in golden** and refuses anything else there: before going back, Restore Stock has to put Owon's into both slots.
- **AGENTS.md says that Owon's image stays as golden.** That is the owner's rule to change.

Place: `0x1C5000`-`0x1FFFFF` is free (236 KB); the copy needs 768 KB (a slot), so the meter logs would give up 133 of 1,175 sectors (11 %). Their oldest logs there go.

## Which features where

Every image has the base, so that any of them is a whole scope: bus, panel, lock and output groups, front end, capture, all of today's edge and pulse
triggers, high resolution, trigger out, traces, persistence, measurements, generator, reload. The register map stays one; FEATURES tells what an image has, and the firmware
already hides what it lacks and keeps its settings.

| Image | Beside the base | Left out | Why |
|---|---|---|---|
| **Scope**, loaded at power-on | sin(x)/x curve, averaging, segments, UART and I2C triggers, CIC2 for high resolution: with the base all of today's | | nobody loses anything |
| **Serial** | a CAN trigger beside UART and I2C, SPI if wanted | sin(x)/x (about 1,080 LUTs, 4 multipliers), averaging (290-380 LUTs), CIC2 (about 130) | frees some 1,500-1,600 LUTs, about 8 %. Segments stay: a packet each is what they are for (owner, 2026-12-25). UART took 400, I2C 125, CAN and SPI are not designed yet |
| **Intensity**, an idea | brightness by how often a point is hit (about 30 memory blocks) | half the record memory or more, persistence | the only wish that memory, not logic, rules out. A third image, so a slow switch or instead of Serial |

**A second image isn't needed yet.** An I2C trigger fits the one image: about 125 LUTs and 30 slices, 87.2 % of them, timing met in 4 builds of 4
([gateware-i2c.md](gateware-i2c.md), 2026-12-25; with CIC2 as well 88.1 %, 5 of 6 with the timing remedy). SPI and CAN on top *likely* won't both; CAN alone is not tried.

## Switching, as the user sees it

- Choosing a trigger that the running image lacks asks once: "Load the serial FPGA image?". The settings are saved, the FPGA loads, the firmware starts over; the capture on screen is lost.
- Refused with the generator on. **Gen Out stands at about +3.5 V while the FPGA loads** (as at power-on), so the box says to take the lead off.
- A power-on always starts Scope. A stored trigger that needs Serial shows as Edge until it is chosen again, as UART does today under an older image.

## Steps

1. **Measure on the scope:** the time of a load (`tools/gateware.py reload`), dark screen included, and Gen Out's 3.5 V. If it is seconds, choose again between A and B.
2. **I2C trigger in the one image.** It fits and meets timing, so stop here: no second image yet. [The image with it](gateware-i2c.md#the-image) is built and packed; open: its test on hardware, with a real bus.
3. **Owon's image copied to the data flash**, checked, golden untouched. Useful by itself: with ours installed, golden holds the scope's only one. Then started once from that copy.
4. **Tell images apart:** a register with the image's kind, a store and an install that know two, `oscupdate.py`, the flasher and the release with two files.
5. **Serial image**, built from the same sources by switches in the top, with its own proof of what it drives and its own bench run.
6. **Golden becomes ours**, after the owner's word on the rule; the cuts of power in `test_gwinstall` for every step of the move; then the switch in the menu.

## For the owner to decide

- May Owon's image leave the FPGA's flash once its copy in the data flash is proven (step 6)?
- What comes second, if that is taken up again: the serial triggers (CAN before SPI) or intensity?
