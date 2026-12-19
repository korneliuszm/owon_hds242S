# FreeHDS flasher

One browser page that puts FreeHDS onto an Owon HDS25S over WebUSB (Chrome or Edge on a desktop):

- **Update over USB**: `app.bin` through the scope's resident loader, as `tools/oscupdate.py` does over USB.
- **First install with a debug probe**: a CMSIS-DAP v2 probe on the SWD pads backs up the whole flash, installs
  `install.bin` into the app range and restores stock from the backup, as `tools/re/mcuflash.py` does.

How it works, its checks and the hardware results: [docs/web-flasher.md](../docs/web-flasher.md).

    npm ci                  # once
    npm run check           # type checks, the fake-scope and fake-probe checks
    npm run build           # dist/
    npx vite preview        # http://localhost:4173 (WebUSB needs localhost or https)

## Licence

GPL-3.0, as the rest of the repository ([LICENSE](../LICENSE)), except the files whose first line says they come from
Fyfar's [OpenOSC Panel](https://github.com/Fyfar/openosc-panel): those are MIT under its author's notice
([LICENSE](LICENSE)).
