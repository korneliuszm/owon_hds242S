# Owon HDS200-series update package (`Scope.upp`)

Status: 2026-12-19. Format checked with our own reader (`tools/upp.py`) on a stock V4.7.1 package
(`HDS2102S_LS`) published by dbscrN/OWON-HDS2102S-Custom-Firmware. The HDS242S package itself has
not been read yet, because owon.com.hk is not reachable from the build environment.

## Container

Every byte has `KEY[offset % 8]` added (mod 256), `KEY = 94 94 90 A1 91 89 91 92`. After removing it:

| Offset | Size | Contents |
|---|---|---|
| `0x00` | 4 | CRC32 (zlib) of bytes `0x04`..end |
| `0x04` | 16 | version, e.g. `V4.7.1` |
| `0x14` | 12 | `UpgradePack` |
| `0x20` | 0x40 | entry 0: FPGA bitstream (type, offset, size, CRC32) |
| `0x60` | 0x40 | entry 1: MCU application (type, offset, size, CRC32) |
| `0xA0` | 0x28 | model tag, e.g. `HDS2102S_LS` |
| `0xC8` | | section data |

Result on V4.7.1: all CRCs match; FPGA section 742 437 bytes, sync word `CC 55 AA 33` at 0x20
(Anlogic, IDCODE `00014C35`); MCU section 458 684 bytes, linked at `0x0800C800`, SP `0x2000FDE8`,
reset `0x0800C945`.

The bootloader (`0x08000000`..`0x0800C7FF`) is not in the package. The package carries no
signature, only CRCs: the bootloader accepts modified packages (reported by two projects).

## What other projects established (not yet checked on our unit)

- One MCU program serves all HDS200 models of a release; the model comes from the per-unit record
  in MCU flash at `0x0807D000` / `0x0807D800` (serial, calibration, upgrade flag). Never write it.
- FPGA on EXMC (16-bit, NE0), register = `0x60000000 + (n << 17)`; the FPGA owns acquisition,
  trigger, trace drawing, LCD, generator DDS. Configured from the GD25Q16 SPI flash next to it.
- MCU keeps a 4-bit 320x240 frame and pushes it to the FPGA.
- DMM is a separate chip on USART1, 9600 8N1.
- MCU debug is SWD (on HDS2202S: header `CO4`). The 6-pin `TMS/TCK/TDO/TDI` header `CO6` next to
  the FPGA on our board is most likely the FPGA's JTAG, not the MCU's. To check with a meter.
- SCPI `:SECurity` sets MCU read protection; malformed SCPI can crash the unit. Don't send either.

## Related projects

| Project | Device | Approach |
|---|---|---|
| [jlpoltrack/FreeHDS](https://github.com/jlpoltrack/FreeHDS) | HDS25S (GD32F303VET6, EG4X20, MXT2088) | full replacement firmware, OpenOSC UI and SCPI, keeps Owon bootloader and FPGA image; HDS242/272 "prepared, untested" |
| [FromAtotheZ/OpenHDS](https://github.com/FromAtotheZ/OpenHDS) | HDS200/300 (dev on HDS2202S) | patch on top of Owon's `Scope.upp`; one user reports it on an HDS242S |
| [dbscrN/OWON-HDS2102S-Custom-Firmware](https://github.com/dbscrN/OWON-HDS2102S-Custom-Firmware) | HDS2102S_LS | patch on V4.7.1 |
| [bve/OpenOSC](https://github.com/bve/OpenOSC) | ZT703S/ZT706S (STM32H7) | UI and SCPI model; hardware too different to fork |

## Our unit (photos, 2026-12-19)

PCB V2.0: GD32F303VGT6 (1 MB flash, 96 KB RAM), 12 MHz crystal, EG4X20BG256 + GD25Q16, ADC marked
MXT2144 (FreeHDS lists MXT2088 for the 242; to confirm).

## Next

1. Fetch the HDS242S `Scope.upp` from Owon and run `tools/upp.py info` on it.
2. Compare its FPGA section with FreeHDS's note that V8 images are the same across HDS25/242/252/272.
3. Before any write: full SWD backup of MCU flash and the SPI flashes.
