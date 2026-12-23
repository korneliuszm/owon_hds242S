// tools/re/spi_xfer.S assembled for the two buses (check-swd.mts assembles it again where the Arm assembler is found): one
// SPI flash transaction from RAM, then BKPT. In: r0 bytes to send, r1 how many, r2 buffer, r3 bytes to receive.
export type SpiBus = { name: 'dataflash' | 'fpgaflash'; spi: number; gpio: number; csmask: number; code: Uint8Array; size: number };

const bytes = (hex: string) => Uint8Array.from(hex.match(/../g)!, (x) => parseInt(x, 16));

export const SPI_CODE = 0x20000000;
// Drive 1: on SPI0, CS PA4; the pins are as the firmware set them up
export const DATA_FLASH: SpiBus = {
  name: 'dataflash', spi: 0x40013000, gpio: 0x40010800, csmask: 0x10, size: 0x800000,
  code: bytes('174c184ddff860a04af6aa2b4ff010062e61002727604ff455772760e7686e6129b110f8017b00f00ef80139f8e743b1caf800b0002700f006f8'
    + '02f8017b013bf5e72e6100bed4f8089019f0020ffad0e760d4f8089019f0010ffad0e7687047003001400008014000300040'),
};
// The FPGA's configuration flash on SPI1, CS PB12
export const FPGA_FLASH: SpiBus = {
  name: 'fpgaflash', spi: 0x40003800, gpio: 0x40010c00, csmask: 0x1000, size: 0x200000,
  code: bytes('174c184ddff860a04af6aa2b4ff480562e61002727604ff455772760e7686e6129b110f8017b00f00ef80139f8e743b1caf800b0002700f006f8'
    + '02f8017b013bf5e72e6100bed4f8089019f0020ffad0e760d4f8089019f0010ffad0e768704700380040000c014000300040'),
};
