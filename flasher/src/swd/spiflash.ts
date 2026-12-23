// The full backup, as tools/re/backup.py: the MCU's flash, its option bytes and both SPI flashes, everything read twice. The
// SPI flashes hang on the MCU, so the core is halted and runs spicode.ts from RAM; that overwrites the firmware's RAM,
// so it ends, a failure too, with a core-only reset with the power hold high. Nothing is written to any flash.
import type { Swd } from './adi';
import { REG_PC } from './adi';
import { DATA_FLASH, FPGA_FLASH, SPI_CODE, type SpiBus } from './spicode';
import { backup, feed, FlashFailed, holdPower, holdWatchdog, mayRun, Refused, same, sha256, STAGE0_BASE, type BackupMeta, type Report } from './gd32';

const TXBUF = 0x20000200, RXBUF = 0x20000400, CHUNK = 0x8000;
const OPTIONS = 0x1ffff800, OPTIONS_LEN = 16;
const RCU_APB1EN = 0x4002101c, SPI1EN = 0x4000, GPIOB_CTL1 = 0x40010c04, GPIOB_BOP = 0x40010c10;
const XFER_MS = 5000;
const READ = 0x03, STATUS = 0x05, JEDEC = 0x9f;
const EG4X20 = [0xcc, 0x55, 0xaa, 0x33, 0xf0, 0x00, 0x00, 0x06, 0x00, 0x01, 0x4c, 0x35]; // an image's start, IDCODE included

// One transaction: up to 4 bytes out, then RXLEN bytes into RXBUF
async function xfer(sw: Swd, tx: number[], rxlen: number) {
  await feed(sw);
  await sw.write32(TXBUF, tx.reduce((w, b, i) => (w | (b << (8 * i))) >>> 0, 0));
  await sw.call(SPI_CODE, [TXBUF, tx.length, RXBUF, rxlen], XFER_MS);
}

async function small(sw: Swd, cmd: number, n: number) {
  await xfer(sw, [cmd], n);
  return (await sw.readBlock(RXBUF, 4)).subarray(0, n);
}

async function readChip(sw: Swd, bus: SpiBus, r: Report): Promise<Uint8Array> {
  await sw.writeCoreReg(REG_PC, SPI_CODE); // before the RAM changes: contact() then knows whose halt it is
  for (let o = 0; o < bus.code.length; o += 4) await sw.write32(SPI_CODE + o, new DataView(bus.code.buffer).getUint32(o, true));
  if (!same(await sw.readBlock(SPI_CODE, bus.code.length), bus.code)) throw new FlashFailed('the code in RAM reads back wrong: check the wiring');
  // The firmware may have been stopped in an erase, during which the chip answers nothing but its status
  for (const end = Date.now() + XFER_MS; (await small(sw, STATUS, 1))[0] & 1;)
    if (Date.now() > end) throw new FlashFailed(`${bus.name}: no answer, or it stays busy`);
  const id = Array.from(await small(sw, JEDEC, 3)), text = id.map((b) => b.toString(16).toUpperCase().padStart(2, '0')).join('');
  if (id[0] === 0 || id[0] === 0xff || id[2] < 16 || id[2] > 24) throw new FlashFailed(`${bus.name}: no believable flash ID (${text})`);
  const size = 2 ** id[2];
  r.log(`${bus.name}: ID ${text}, reading ${size / 1024} KB twice${size === bus.size ? '' : ` (expected ${bus.size / 1024} KB)`}`);
  const reads = [new Uint8Array(size), new Uint8Array(size)];
  for (const [k, out] of reads.entries())
    for (let a = 0; a < size; a += CHUNK) {
      await xfer(sw, [READ, a >>> 16, (a >>> 8) & 0xff, a & 0xff], CHUNK);
      out.set(await sw.readBlock(RXBUF, CHUNK), a);
      r.progress(bus.name, k * size + a + CHUNK, 2 * size);
    }
  if (!same(reads[0], reads[1])) throw new FlashFailed(`${bus.name}: the two reads differ: check the wiring and read again`);
  return reads[0];
}

// Halts, reads both chips, gives the FPGA's bus back and starts the firmware over
async function spiFlashes(sw: Swd, r: Report): Promise<{ data: Uint8Array; fpga: Uint8Array }> {
  let ctl1: number | null = null;
  await holdWatchdog(sw);
  if ((await sw.halted()) && !(await mayRun(sw))) throw new Refused('the scope is halted in an unfinished write: install or restore first');
  if ((await sw.read32(STAGE0_BASE)) === 0xffffffff) throw new Refused('no firmware on the scope to start again afterwards: install or restore first');
  try {
    await sw.halt();
    await holdPower(sw);
    const data = await readChip(sw, DATA_FLASH, r); // first: its pins are the firmware's own
    // SPI1's clock on; CS (PB12) high, then push-pull; PB13 and PB15 alternate, PB14 an input
    ctl1 = await sw.read32(GPIOB_CTL1);
    await sw.write32(RCU_APB1EN, ((await sw.read32(RCU_APB1EN)) | SPI1EN) >>> 0);
    await sw.write32(GPIOB_BOP, FPGA_FLASH.csmask);
    await sw.write32(GPIOB_CTL1, ((ctl1 & 0xffff) | 0xb4b30000) >>> 0);
    const fpga = await readChip(sw, FPGA_FLASH, r);
    await startOver(sw, ctl1);
    r.log('both SPI flashes read; the scope starts again');
    return { data, fpga };
  } catch (e) {
    const why = (e as Error).message;
    for (let i = 0; i < 2; i++) {
      try {
        await sw.recover();
        await startOver(sw, ctl1);
        throw new FlashFailed(`${why}. Nothing was changed; the scope starts again`);
      } catch (e2) {
        if (e2 instanceof FlashFailed) throw e2;
      }
    }
    throw new FlashFailed(`${why}. The scope may still be stopped: connect the probe again, which starts it`);
  }
}

async function startOver(sw: Swd, ctl1: number | null) {
  await sw.halt();
  if (ctl1 !== null) await sw.write32(GPIOB_CTL1, ctl1);
  await holdPower(sw);
  await feed(sw);
  if (!(await sw.resetRun())) throw new Error('the core did not start');
}

export type FullBackup = { files: { name: string; data: Uint8Array }[]; meta: BackupMeta };
export const fullBackupName = (uid: string) => `hds25s-${uid}-full`;

// The files of a backup.py folder, its SHA256SUMS too (`backup.py --check` takes them), and the sidecar of backup()
export async function fullBackup(sw: Swd, r: Report): Promise<FullBackup> {
  return addRest(sw, await backup(sw, r), r);
}

// The page's backup: everything, or if the rest can't be read the MCU's flash alone and why. That much must do for an
// install: a scope left in an unfinished write can't run the rest, and only an install or a restore repairs it
export async function pageBackup(sw: Swd, r: Report): Promise<{ flash: Uint8Array; meta: BackupMeta; full: FullBackup | null; why: string }> {
  const b = await backup(sw, r);
  try {
    return { ...b, full: await addRest(sw, b, r), why: '' };
  } catch (e) {
    return { ...b, full: null, why: (e as Error).message };
  }
}

async function addRest(sw: Swd, { flash, meta }: { flash: Uint8Array; meta: BackupMeta }, r: Report): Promise<FullBackup> {
  const options = await sw.readBlock(OPTIONS, OPTIONS_LEN);
  if (!same(options, await sw.readBlock(OPTIONS, OPTIONS_LEN))) throw new FlashFailed('the two reads of the option bytes differ: read again');
  const { data, fpga } = await spiFlashes(sw, r);
  if (data.every((b) => b === 0xff)) r.log('note: the data flash is blank');
  const start = fpga.findIndex((b) => b !== 0xff);
  if (start < 0 || !EG4X20.every((b, i) => fpga[start + i] === b)) r.log("note: the FPGA's flash does not start with an EG4X20 image");
  const files = [
    { name: 'gd32f303-flash-a.bin', data: flash }, { name: 'gd32f303-optbytes.bin', data: options },
    { name: 'dataflash.bin', data }, { name: 'fpgaflash.bin', data: fpga },
  ];
  let sums = '';
  for (const f of files) sums += `${await sha256(f.data)}  ${f.name}\n`;
  const text = (s: string) => new TextEncoder().encode(s);
  files.push({ name: 'SHA256SUMS', data: text(sums) }, { name: 'backup.json', data: text(JSON.stringify(meta, null, 2) + '\n') });
  return { files, meta };
}
