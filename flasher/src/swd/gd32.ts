// The scope's GD32F303 over SWD: tools/re/mcuflash.py's session, guards and install checks (backup, write-app,
// restore-app). Only FMC page erase and halfword program, only inside 0x0800C800-0x0807CFFF (docs/web-flasher.md).
import { crc32, hex8 } from '../fw/update';
import { Swd, SwdError, REG_PC, REG_SPECIAL, type Batch } from './adi';
import { DATA_FLASH, FPGA_FLASH, SPI_CODE } from './spicode';

// Repeated from FreeHDS src/layout.h (tools/check_layout.py compares them)
export const FLASH_PAGE = 0x800;
export const RAM_BASE = 0x20000000;
export const MAILBOX_ADDR = 0x2000fff0;
export const GPIOB_CTL1 = 0x40010c04;
export const STAGE0_BASE = 0x0800c800;
export const STAGE0_BASE_1M = 0x0800d000; // only to start a stopped core again there
export const STAGE0_SIZE = 0x800;
export const COMMIT_PAGE = 0x0807c800;
export const SLOT_SIZE = 0x8000;
export const SLOT_B_BASE = 0x08074800;
export const SLOT_A_BASE = 0x0806c800;
export const APP_BASE = 0x0800d000;
export const APP_MAX = 0x5f800;
export const SLOT_IMAGE_MAX = 0x7800;
export const SLOT_HEADER_OFF = 0x7800;
export const LOADER_TAG_OFF = 0x100;
export const FLASH_END = 0x0807d000;
export const STAGE0_TAG_OFF = 0x7f0;
export const STAGE0_VERSION = 3;
export const COMMIT_MAGIC = 0x4f53434c;
export const SLOT_MAGIC = 0x4f534c53;
export const STAGE0_TAG_MAGIC = 0x4f535330;
export const LOADER_TAG_MAGIC = 0x4f534c54;
// The first layout, only to refuse its install.bin by name (as mcuflash.py)
const V1_SLOT_SIZE = 0xc000, V1_SLOT_A_BASE = 0x0800d000, V1_SLOT_B_BASE = 0x08019000;

export const SWD_HZ = 2_000_000; // 1-8 MHz all read cleanly on a real GND pin (2026-12-07, docs/hardware); 2 MHz leaves margin
export const FLASH = 0x08000000;
export const FLASH_SIZE = 0x80000;
const DUMP_BOOT_END = STAGE0_BASE; // Owon's bootloader: 0x08000000-0x0800C7FF
const UID = 0x1ffff7e8, FLASH_KB = 0x1ffff7e0, DBGMCU_IDCODE = 0xe0042000, DBGMCU_CTL = 0xe0042004, FWDGT_HOLD = 0x100;
const PARAM = 0x0807d000, REC_VERSION = 0x0807d814, REC_MODEL = 0x0807d83c, REC_PANEL = 0x0807d87c;
// The boards FreeHDS runs on, by the model string in the unit's record: as tools/re/mcuflash.py and src/model.c
export const MODEL_RE = "^HDS2(-25-2|-25|42|52|72)S?_1$";
const RCU_APB2EN = 0x40021018, GPIOA_CTL0 = 0x40010800, GPIOA_BOP = 0x40010810, FWDGT_CTL = 0x40003000;
const FMC_KEY0 = 0x40022004, FMC_STAT0 = 0x4002200c, FMC_CTL0 = 0x40022010, FMC_ADDR0 = 0x40022014, FMC_OBSTAT = 0x4002201c;
const KEY1 = 0x45670123, KEY2 = 0xcdef89ab;
const SPC = 0x2; // OBSTAT: read protection on
const PG = 0x1, PER = 0x2, START = 0x40, LOCK = 0x80, BUSY = 0x1, ERRORS = 0x14, CLEAR = 0x34;
const ERASE_MS = 800; // per page
const ERASE_GROUP = 16; // pages between watchdog feeds, as mcuflash
const CHUNK = 0x8000; // bytes programmed between watchdog feeds, as mcuflash
const HALF_COST = 30; // request bytes of one halfword program and its BUSY poll, at most

export class Refused extends Error {}
export class FlashFailed extends Error {}

export type Report = { log(text: string): void; progress(phase: string, done: number, total: number): void };

const hex = (n: number) => `0x${(n >>> 0).toString(16).padStart(8, '0')}`;
const u32 = (b: Uint8Array, o: number) => (b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24)) >>> 0;
export const same = (a: Uint8Array, b: Uint8Array) => a.length === b.length && a.every((x, i) => x === b[i]);

export async function sha256(b: Uint8Array) {
  const d = new Uint8Array(await crypto.subtle.digest('SHA-256', b as Uint8Array<ArrayBuffer>));
  return Array.from(d, (x) => x.toString(16).padStart(2, '0')).join('');
}

// --- The guard: every erase and program goes through it

// Why [ADDR, ADDR + LEN) may not be erased or programmed in steps of ALIGN; null when it lies inside the app range
export function guard(addr: number, len: number, align: number): string | null {
  const ok = [addr, len, align].every(Number.isInteger) && align > 0 && len > 0 && addr % align === 0 && len % align === 0
    && addr >= STAGE0_BASE && addr + len <= FLASH_END;
  return ok ? null : `refused: ${hex(addr)} (+${len}) is not a ${align}-byte step inside ${hex(STAGE0_BASE)}-${hex(FLASH_END - 1)}`;
}

function allow(addr: number, len: number, align: number) {
  const why = guard(addr, len, align);
  if (why) throw new Refused(why);
}

// --- install.bin checks, ported from mcuflash.py with its messages

function vectorsOk(img: Uint8Array, base: number, length: number): boolean {
  if (img.length < 8) return false;
  const sp = u32(img, 0), reset = u32(img, 4);
  return RAM_BASE < sp && sp <= MAILBOX_ADDR && sp % 8 === 0 && (reset & 1) === 1 && base <= reset - 1 && reset - 1 < base + length;
}

// Why PAGE is not a stage 0 of the current layout, empty if it is
export function checkStage0(page: Uint8Array): string[] {
  const why: string[] = [];
  if (!(page.length >= 8 && page.length <= STAGE0_SIZE)) return [`${page.length} bytes; a stage 0 is at most one page (${STAGE0_SIZE})`];
  if (!vectorsOk(page, STAGE0_BASE, STAGE0_SIZE)) why.push('no stage 0 vectors (stack word, and an entry inside its own page)');
  else if (u32(page, 4) - 1 >= STAGE0_BASE + STAGE0_TAG_OFF) why.push('the entry point lies in or past the version tag');
  const full = new Uint8Array(STAGE0_SIZE).fill(0xff);
  full.set(page);
  if (u32(full, STAGE0_TAG_OFF) !== STAGE0_TAG_MAGIC || u32(full, STAGE0_TAG_OFF + 4) < STAGE0_VERSION)
    why.push(`no stage 0 version tag of ${STAGE0_VERSION} at page offset 0x${STAGE0_TAG_OFF.toString(16)} (a stage 0 of an older layout?)`);
  return why;
}

// The loader version of IMG, one whole slot (its last page the header; 48 KB in V1, 32 KB now), when header,
// vectors, tag and CRC check out as stage 0 would judge it
function slotOk(img: Uint8Array, base: number): number | null {
  const headerOff = img.length - FLASH_PAGE;
  if (headerOff < LOADER_TAG_OFF + 8) return null;
  const [magic, version, length, crc, check] = [0, 4, 8, 12, 16].map((o) => u32(img, headerOff + o));
  const ok = magic === SLOT_MAGIC && check === (~(magic ^ version ^ length ^ crc) >>> 0) && version !== 0
    && LOADER_TAG_OFF + 8 <= length && length <= headerOff && vectorsOk(img, base, length)
    && u32(img, LOADER_TAG_OFF) === LOADER_TAG_MAGIC && u32(img, LOADER_TAG_OFF + 4) === version
    && crc32(img.subarray(0, length)) === crc;
  return ok ? version : null;
}

function isV1Install(data: Uint8Array): boolean {
  return [V1_SLOT_A_BASE, V1_SLOT_B_BASE].every((base) =>
    slotOk(data.subarray(base - STAGE0_BASE, base - STAGE0_BASE + V1_SLOT_SIZE), base) !== null);
}

// Why DATA is not a complete FreeHDS install image (build/install.bin, layout V3), empty if it is
export function checkInstall(data: Uint8Array): string[] {
  const size = COMMIT_PAGE + 16 - STAGE0_BASE;
  if (data.length !== size) return [`${data.length} bytes; an install image is ${size} (stage 0 up to the commit record)`];
  if (isV1Install(data))
    return ['an install image of the first layout (V1), no longer supported: build the current install.bin (layout V3; docs/install-recovery.md section 7)'];
  let end = STAGE0_SIZE;
  while (end > 0 && data[end - 1] === 0xff) end--;
  const why = checkStage0(end ? data.subarray(0, end) : data.subarray(0, 8)).map((w) => `stage 0: ${w}`);
  const versions = (['A', 'B'] as const).map((name) => {
    const base = name === 'A' ? SLOT_A_BASE : SLOT_B_BASE;
    const v = slotOk(data.subarray(base - STAGE0_BASE, base - STAGE0_BASE + SLOT_SIZE), base);
    if (v === null) why.push(`loader slot ${name} is not a valid loader slot`);
    return v;
  });
  if (versions.every((v) => v === null)) why.push('no valid loader slot: stage 0 would have nothing to start');
  const rec = COMMIT_PAGE - STAGE0_BASE, appOff = APP_BASE - STAGE0_BASE;
  const [magic, length, crc, check] = [0, 4, 8, 12].map((o) => u32(data, rec + o));
  const app = data.subarray(appOff, appOff + length);
  if (!(magic === COMMIT_MAGIC && check === (~(magic ^ length ^ crc) >>> 0) && length >= 8 && length <= APP_MAX
    && vectorsOk(app, APP_BASE, length) && crc32(app) === crc))
    why.push('no intact main image with a matching commit record');
  return why;
}

// Why DUMP can't be a full flash dump to restore from, null if it can
export function checkDump(dump: Uint8Array): string | null {
  return dump.length === FLASH_SIZE ? null : `${dump.length} bytes, expected a full 512 KB dump`;
}

// --- The target

export type Target = { dpidr: string; idcode: string; uid: string; app: string };

// What the app range holds, from its first page
export function describeApp(page: Uint8Array): string {
  if (page.every((b) => b === 0xff)) return 'erased (nothing after the bootloader)';
  if (page.length >= STAGE0_SIZE && u32(page, STAGE0_TAG_OFF) === STAGE0_TAG_MAGIC) return `FreeHDS (stage 0 V${u32(page, STAGE0_TAG_OFF + 4)})`;
  if (vectorsOk(page, STAGE0_BASE, FLASH_END - STAGE0_BASE)) return 'not FreeHDS: likely Owon stock firmware';
  return 'unknown contents';
}

async function readUid(sw: Swd) {
  const b = await sw.readBlock(UID, 12);
  return [0, 4, 8].map((o) => hex8(u32(b, o))).join(''); // as the firmware's USB serial
}

// --- Contact (tools/re/swd_guard.tcl: the same rules)

// The bootloader's watchdog runs on while the core is halted, and its reset switches the scope off after 19 s
// (docs/hardware): so hold it for a halted core (bit 8), and fill it up, before anything else
export async function holdWatchdog(sw: Swd) {
  await sw.write32(DBGMCU_CTL, ((await sw.read32(DBGMCU_CTL)) | FWDGT_HOLD) >>> 0);
  await feed(sw);
}

const bootEntry = async (sw: Swd) => ((await sw.read32(FLASH + 4)) & ~1) >>> 0;

// Device ID and flash size, both as read on a unit; only the two together name a board (swd_guard.tcl chip_board).
// Nothing here installs on the newer HDS242S's 1 MB MCU, but a core the probe stopped there must run on
const chipOf = async (sw: Swd) => ({ id: (await sw.read32(DBGMCU_IDCODE)) & 0xfff, kb: (await sw.read32(FLASH_KB)) & 0xffff });
const is512K = (c: { id: number; kb: number }) => c.id === 0x414 && c.kb === 512;
const is1M = (c: { id: number; kb: number }) => c.id === 0x430 && c.kb === 1024;

// May a core found halted run on? On an MCU of no board of ours: nothing of ours was ever there. Else not in an unfinished write (our session: the bootloader's entry with interrupts masked),
// not in a tool's code in RAM, not without an app: the bootloader would drop the power hold
export async function mayRun(sw: Swd) {
  let chip = await chipOf(sw);
  if (!is512K(chip) && !is1M(chip)) chip = await chipOf(sw); // one garbled read must not start an unfinished write
  if (!is512K(chip) && !is1M(chip)) return true;
  const [app, size] = is1M(chip) ? [STAGE0_BASE_1M, 2 * FLASH_SIZE] : [STAGE0_BASE, FLASH_SIZE];
  const pc = await sw.readCoreReg(REG_PC), primask = (await sw.readCoreReg(REG_SPECIAL)) & 1;
  if (pc < FLASH || pc >= FLASH + size || (primask && pc === await bootEntry(sw))) return false;
  return (await sw.read32(app)) !== 0xffffffff;
}

// Halted in the full backup's code (spiflash.ts): its page was closed or the probe pulled out
async function inSpiRead(sw: Swd) {
  const pc = await sw.readCoreReg(REG_PC), n = DATA_FLASH.code.length;
  if (pc < SPI_CODE || pc >= SPI_CODE + n) return false;
  const ram = await sw.readBlock(SPI_CODE, n);
  // At its entry it may have been cut short while the code was written, first word first
  const ours = ({ code }: { code: Uint8Array }) => same(ram, code) || (pc === SPI_CODE && same(ram.subarray(0, 4), code.subarray(0, 4)));
  return (ours(DATA_FLASH) || ours(FPGA_FLASH)) && (await sw.read32(is1M(await chipOf(sw)) ? STAGE0_BASE_1M : STAGE0_BASE)) !== 0xffffffff;
}

// Every flash read then ends in a FAULT, and taking the protection off erases the whole MCU: nothing here may go on.
// Two reads must agree, as one garbled one must not start an unfinished write. Nothing of ours is on it: a core the probe
// stopped runs on, as with swd_guard.tcl, or the held watchdog would keep the scope on and frozen
async function refuseProtected(sw: Swd) {
  if (!((await sw.read32(FMC_OBSTAT)) & (await sw.read32(FMC_OBSTAT)) & SPC)) return;
  if (await sw.halted().catch(() => false)) await sw.resume().catch(() => {}); // the refusal says what to do if it stays frozen
  throw new Refused("this MCU is read-protected: its flash can't be read, so it can't be backed up and FreeHDS can't be installed. Nothing was written. "
    + "Don't let any tool unlock it or remove the protection: that erases the whole MCU, with the only copy of the scope's calibration. "
    + 'Unplug the probe, then switch the scope off and on; if it stays frozen, unplug its USB cable and disconnect the battery briefly');
}

// Right after connecting. A probe may stop the core by itself (yapicoprobe, 2026-12-19): it is started again where safe
export async function contact(sw: Swd, r: Report): Promise<'running' | 'resumed' | 'halted'> {
  await holdWatchdog(sw);
  await refuseProtected(sw); // before any look at the flash
  if (!(await sw.halted())) return 'running';
  if (await inSpiRead(sw)) {
    await holdPower(sw);
    // PB12-15 may still drive the FPGA's configuration flash, and a core reset leaves them: floating, as both firmwares do
    await sw.write32(GPIOB_CTL1, (((await sw.read32(GPIOB_CTL1)) & 0xffff) | 0x44440000) >>> 0);
    if (!(await sw.resetRun())) throw new SwdError('the core did not start again: switch the scope off and on');
    r.log('the scope was stopped in a full backup cut short: started again');
    return 'resumed';
  }
  if (!(await mayRun(sw))) {
    r.log('the core was found halted in an unfinished write: left halted; install or restore to finish it');
    return 'halted';
  }
  await sw.resume();
  r.log('the core was found halted (the probe stops it on contact): running again');
  return 'resumed';
}

// Reads who is there; refuses anything but a GD32F303 with 512 KB (device ID 0x414)
export async function identify(sw: Swd): Promise<Target> {
  const idcode = await sw.read32(DBGMCU_IDCODE), kb = (await sw.read32(FLASH_KB)) & 0xffff;
  if ((idcode & 0xfff) !== 0x414 || kb !== 512)
    throw new Refused(`not the scope's GD32F303: device ID 0x${(idcode & 0xfff).toString(16)}, ${kb} KB flash (expected 0x414, 512 KB)`);
  return { dpidr: hex8(sw.dpidr), idcode: hex8(idcode), uid: await readUid(sw), app: describeApp(await sw.readBlock(STAGE0_BASE, STAGE0_SIZE)) };
}

// --- Backup (read only; the firmware keeps running)

export type BackupMeta = {
  uid: string; date: string; size: number; sha256: string; crc32: string; param: string;
  model: string; version: string; panel: string; dpidr: string; idcode: string; app: string;
};

// A NUL-ended printable string of up to 20 bytes at ADDR in the dump, '' if none
function text(flash: Uint8Array, addr: number) {
  const b = flash.subarray(addr - FLASH, addr - FLASH + 20);
  const n = b.indexOf(0);
  const s = b.subarray(0, n < 0 ? b.length : n);
  return s.length && s.every((c) => c >= 0x20 && c < 0x7f) ? String.fromCharCode(...s) : '';
}

const hexBytes = (flash: Uint8Array, addr: number, n: number) =>
  Array.from(flash.subarray(addr - FLASH, addr - FLASH + n), (x) => x.toString(16).padStart(2, '0')).join('');

// A saved file's name: the model in the unit's record without its board number (HDS242S_1), and the unit ID
export const backupName = (m: { model: string; uid: string }, end: 'backup.zip' | 'flash.bin' | 'flash.json') =>
  `${m.model.replace(/_1$/, '').replace(/[^A-Za-z0-9_-]/g, '') || 'scope'}-${m.uid}-${end}`;

// The whole 512 KB, read twice and compared, and its sidecar
export async function backup(sw: Swd, r: Report): Promise<{ flash: Uint8Array; meta: BackupMeta }> {
  const t = await identify(sw);
  r.log(`unit ${t.uid}: reading 512 KB twice`);
  const first = await sw.readBlock(FLASH, FLASH_SIZE, (d) => r.progress('read', d, 2 * FLASH_SIZE));
  const again = await sw.readBlock(FLASH, FLASH_SIZE, (d) => r.progress('read', FLASH_SIZE + d, 2 * FLASH_SIZE));
  if (!same(first, again)) throw new FlashFailed('the two reads differ: check the wiring and read again');
  if ((await readUid(sw)) !== t.uid) throw new FlashFailed('the unit ID changed during the read');
  const meta: BackupMeta = {
    uid: t.uid, date: new Date().toISOString(), size: FLASH_SIZE, sha256: await sha256(first), crc32: hex8(crc32(first)),
    param: hexBytes(first, PARAM, 16),
    model: text(first, REC_MODEL), version: text(first, REC_VERSION),
    panel: hexBytes(first, REC_PANEL, 2), dpidr: t.dpidr, idcode: t.idcode, app: t.app,
  };
  if (await sw.halted()) await contact(sw, r); // the probe may stop the core later than at contact
  r.log(`backup: sha256 ${meta.sha256}${meta.model ? `, ${meta.model} ${meta.version}, display type bytes ${meta.panel}` : ''}`);
  return { flash: first, meta };
}

// --- The write session (mcuflash.py SESSION and program_app)

export async function holdPower(sw: Swd) { // PA1 = power hold: GPIOA clock on, PA1 push-pull output, high
  await sw.write32(RCU_APB2EN, (await sw.read32(RCU_APB2EN)) | 0x4);
  await sw.write32(GPIOA_CTL0, (((await sw.read32(GPIOA_CTL0)) & ~0xf0) | 0x30) >>> 0);
  await sw.write32(GPIOA_BOP, 0x2);
}

export const feed = (sw: Swd) => sw.write32(FWDGT_CTL, 0xaaaa);

// FWDGT held; halt; power held; core-only reset into a halt; power held again; PRIMASK set
async function prepare(sw: Swd, r: Report) {
  await holdWatchdog(sw);
  await sw.halt();
  await holdPower(sw);
  const pc = await sw.resetHalt();
  const entry = await bootEntry(sw);
  if (pc !== entry) throw new FlashFailed(`core reset: PC ${hex(pc)}, not the bootloader's entry ${hex(entry)}`);
  await holdPower(sw);
  await sw.writeCoreReg(REG_SPECIAL, (((await sw.readCoreReg(REG_SPECIAL)) & ~0xff) | 1) >>> 0);
  r.log(`halted at the reset vector (${hex(pc)}), watchdog held, power held, interrupts masked`);
}

async function fmcUnlock(sw: Swd) {
  if ((await sw.read32(FMC_CTL0)) & LOCK) {
    await sw.write32(FMC_KEY0, KEY1);
    await sw.write32(FMC_KEY0, KEY2);
  }
  if ((await sw.read32(FMC_CTL0)) & LOCK) throw new FlashFailed('FMC did not unlock');
  await sw.write32(FMC_STAT0, CLEAR);
}

async function fmcCheck(sw: Swd, what: string) {
  const s = await sw.read32(FMC_STAT0);
  if (s & ERRORS) throw new FlashFailed(`${what}: FMC error, STAT0 0x${s.toString(16)}`);
}

async function erasePage(sw: Swd, p: number) {
  allow(p, FLASH_PAGE, FLASH_PAGE);
  const b = sw.batch();
  b.write32(FMC_CTL0, PER);
  b.write32(FMC_ADDR0, p);
  b.write32(FMC_CTL0, PER | START);
  await sw.run(b);
  for (const end = Date.now() + ERASE_MS; (await sw.read32(FMC_STAT0)) & BUSY;)
    if (Date.now() > end) throw new FlashFailed(`erase ${hex(p)}: FMC busy timeout`);
  await sw.write32(FMC_CTL0, 0);
  await fmcCheck(sw, `erase ${hex(p)}`);
}

// One halfword program and its BUSY poll; the guard sees every address
function programHalf(b: Batch, addr: number, v: number) {
  allow(addr, 2, 2);
  b.write16(addr, v);
  b.until32(FMC_STAT0, BUSY, 0);
}

// Programs DATA at BASE (erased before), halfword by halfword; erased halfwords (0xFFFF) are skipped
async function program(sw: Swd, base: number, data: Uint8Array, r: Report) {
  allow(base, data.length, 2);
  await sw.setMatchMask(BUSY);
  await sw.write32(FMC_CTL0, PG);
  for (let off = 0; off < data.length; off += CHUNK) {
    await feed(sw);
    const batches: Batch[] = [];
    let b = sw.batch();
    const close = () => {
      b.read32(FMC_STAT0); // the batch's end: STAT0's error bits stay set until cleared
      batches.push(b);
      b = sw.batch(b);
    };
    for (let o = off; o < Math.min(off + CHUNK, data.length); o += 2) {
      const v = data[o] | (data[o + 1] << 8);
      if (v === 0xffff) continue;
      if (b.size() + HALF_COST + 1 > sw.dap.packetSize) close();
      programHalf(b, base + o, v);
    }
    if (b.count) close();
    await sw.runAll(batches, (words) => {
      if (words[0] & ERRORS) throw new FlashFailed(`program near ${hex(base + off)}: FMC error, STAT0 0x${words[0].toString(16)}`);
    });
    r.progress('program', Math.min(off + CHUNK, data.length), data.length);
  }
  await sw.write32(FMC_CTL0, 0);
  await fmcCheck(sw, 'program');
}

// Erase the whole app range, program DATA at its start, lock, verify the whole range, then start the core.
// A failure locks the FMC and leaves the core halted with power held: rerun to retry (bootloader untouched).
async function programApp(sw: Swd, input: Uint8Array, backupUid: string | null, r: Report): Promise<void> {
  const data = new Uint8Array(input.length + (input.length % 2)).fill(0xff);
  data.set(input);
  const t = await identify(sw);
  if (!backupUid) throw new Refused('no backup of this unit was saved in this session: back it up first');
  if (t.uid !== backupUid) throw new Refused(`this unit (${t.uid}) is not the one backed up (${backupUid}): back it up first`);
  allow(STAGE0_BASE, data.length, 2);
  const want = new Uint8Array(FLASH_END - STAGE0_BASE).fill(0xff);
  want.set(data);
  const pages = (FLASH_END - STAGE0_BASE) / FLASH_PAGE;
  try {
    await prepare(sw, r);
    await fmcUnlock(sw);
    for (let i = 0; i < pages; i++) {
      if (i % ERASE_GROUP === 0) await feed(sw);
      await erasePage(sw, STAGE0_BASE + i * FLASH_PAGE);
      r.progress('erase', i + 1, pages);
    }
    r.log(`erased ${pages} pages`);
    await program(sw, STAGE0_BASE, data, r);
    await sw.write32(FMC_CTL0, LOCK);
    await feed(sw);
    const got = await sw.readBlock(STAGE0_BASE, want.length, (d) => r.progress('verify', d, want.length));
    const bad = got.findIndex((x, i) => x !== want[i]);
    if (bad >= 0) throw new FlashFailed(`verify: ${hex(STAGE0_BASE + bad)} reads 0x${got[bad].toString(16)}, expected 0x${want[bad].toString(16)}`);
  } catch (e) {
    await sw.recover().catch(() => {});
    await sw.write32(FMC_CTL0, LOCK).catch(() => {});
    throw new FlashFailed(`${(e as Error).message}. FAIL: the app range does not match the image; rerun to retry `
      + '(bootloader untouched; the scope stays halted with its power held)');
  }
  r.log(`PASS: ${data.length} bytes written and verified, sha256 ${await sha256(data)}; reset`);
  if (!(await sw.resetRun())) throw new SwdError('written and verified, but the core did not start: power-cycle the scope');
}

// write-app: only a complete V3 install.bin
export async function install(sw: Swd, img: Uint8Array, backupUid: string | null, r: Report) {
  const why = checkInstall(img);
  if (why.length) throw new Refused(`not a FreeHDS install image (build/install.bin): ${why.join('; ')}`);
  const rec = new Uint8Array(0x100).fill(0xff); // the model alone, where text() looks for it
  rec.set(await sw.readBlock(REC_MODEL, 20));
  const model = text(rec, FLASH);
  if (!new RegExp(MODEL_RE).test(model)) throw new Refused(`FreeHDS does not run on this model (${model || 'no model in its record'}): nothing was written`);
  await programApp(sw, img, backupUid, r);
}

export type RestoreCheck = { bootMatch: boolean; appMatch: boolean };

// Read only: does the dump's bootloader equal this unit's, and does its app range already hold the dump's?
export async function checkRestore(sw: Swd, dump: Uint8Array, r: Report): Promise<RestoreCheck> {
  const why = checkDump(dump);
  if (why) throw new Refused(why);
  const total = FLASH_END - FLASH;
  const now = await sw.readBlock(FLASH, total, (d) => r.progress('read', d, total));
  return { bootMatch: same(now.subarray(0, DUMP_BOOT_END - FLASH), dump.subarray(0, DUMP_BOOT_END - FLASH)),
    appMatch: same(now.subarray(STAGE0_BASE - FLASH), dump.subarray(STAGE0_BASE - FLASH, FLASH_END - FLASH)) };
}

// restore-app: the app range from a full dump whose bootloader is this unit's
export async function restore(sw: Swd, dump: Uint8Array, backupUid: string | null, r: Report) {
  const why = checkDump(dump);
  if (why) throw new Refused(why);
  const boot = await sw.readBlock(FLASH, DUMP_BOOT_END - FLASH);
  if (!same(boot, dump.subarray(0, DUMP_BOOT_END - FLASH)))
    throw new Refused("the dump's bootloader differs from this unit's: not a dump of this scope");
  await programApp(sw, dump.subarray(STAGE0_BASE - FLASH, FLASH_END - FLASH), backupUid, r);
}
