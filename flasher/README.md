# FreeHDS flasher

One browser page that puts FreeHDS onto Owon's HDS25, HDS242 and HDS272
(with or without the generator, S) over WebUSB (Chrome or Edge on a desktop):

- **Update over USB**: `app.bin` through the scope's resident loader, and the FPGA image to the running firmware, which
  installs it by itself, as `tools/oscupdate.py` does over USB.
- **First install with a debug probe**: a CMSIS-DAP v2 probe on the SWD pads backs up the MCU's flash (or everything: both SPI
  flashes too, as `tools/re/backup.py`), installs
  `install.bin` into the app range and restores stock from the backup, as `tools/re/mcuflash.py` does.

Both take the latest release's files, which the Pages build puts beside the page (`release/`); one's own can be picked.

How it works, its checks and the hardware results: [docs/web-flasher.md](../docs/web-flasher.md).

    npm ci                  # once
    npm run check           # type checks, the fake-scope and fake-probe checks
    npm run build           # dist/
    npx vite preview        # http://localhost:4173 (WebUSB needs localhost or https)
    npm run release:files -- <folder> <tag> public/release   # a release's files for dev and preview

## Licence

GPL-3.0, as the rest of the repository ([LICENSE](../LICENSE)), except the files whose first line says they come from
Fyfar's [OpenOSC Panel](https://github.com/Fyfar/openosc-panel): those are MIT under its author's notice
([LICENSE](LICENSE)).
