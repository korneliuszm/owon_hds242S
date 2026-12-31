// Self-check for src/swd/ (first install over SWD, as tools/re/mcuflash.py) against a fake CMSIS-DAP probe and a fake
// GD32F303: DP/AP, 512 KB flash with the FMC's rules, the core's debug registers, PA1 and the watchdog. Run: `npm run check`.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { crc32 } from '../src/fw/update.ts';
import { Dap, type Transport } from '../src/swd/dap.ts';
import { Swd } from '../src/swd/adi.ts';
import {
  MODEL_RE, APP_BASE, COMMIT_MAGIC, COMMIT_PAGE, FLASH, FLASH_END, FLASH_PAGE, FLASH_SIZE, LOADER_TAG_MAGIC, LOADER_TAG_OFF, SLOT_A_BASE,
  SLOT_B_BASE, SLOT_MAGIC, SLOT_SIZE, STAGE0_BASE, STAGE0_BASE_1M, STAGE0_TAG_MAGIC, STAGE0_TAG_OFF, STAGE0_VERSION, SWD_HZ,
  backup, backupName, checkDump, checkInstall, checkRestore, contact, guard, identify, install, restore,
} from '../src/swd/gd32.ts';
import { DATA_FLASH, FPGA_FLASH, SPI_CODE } from '../src/swd/spicode.ts';
import { fullBackup, pageBackup } from '../src/swd/spiflash.ts';
import { zip } from '../src/zip.ts';
import { check, passed } from './count.mts';

const UID = [0x01234567, 0x89abcdef, 0x31323334];
const UID_TEXT = '0123456789ABCDEF31323334';
const BOOT_ENTRY = 0x08000144;
const put32 = (b: Uint8Array, o: number, v: number) => new DataView(b.buffer, b.byteOffset).setUint32(o, v >>> 0, true);
const get32 = (b: Uint8Array, o: number) => new DataView(b.buffer, b.byteOffset).getUint32(o, true);
const fill = (b: Uint8Array, from: number, to: number, seed: number) => { for (let i = from; i < to; i++) b[i] = (i * 131 + seed) & 0xff; };

const chip = (log2: number, seed: number) => { const b = new Uint8Array(2 ** log2); for (let i = 0; i < b.length; i++) b[i] = ((i * 131) ^ (i >>> 8) ^ seed) & 0xff; return b; };

// --- the fake GD32F303: what mcuflash's session touches, strict about everything else
class FakeGd32 {
  flash = new Uint8Array(FLASH_SIZE);
  events: string[] = [];
  writes = 0; // memory writes of any kind
  halted = false; cHalt = false; debugen = false; demcr = 0; pc = 0x08003456; special = 0; dcrdr = 0;
  dbgmcu = 0; unheld = 0; rcu = 0; gpioCtl0 = 0x44444444; octl = 0; feeds = 0;
  locked = true; key = 0; ctl = 0x80; stat = 0; addr = 0; busy = 0;
  corruptAt = -1; // a halfword that programs wrong (a weak cell): only the read back can see it
  skipErase = -1; // a page whose erase does nothing

  ram = new Uint8Array(0x10000);
  regs = [0, 0, 0, 0]; xpsr = 0x0600fc00; // halted inside an IT block
  apb1 = 0; ctl1B = 0x44444444; octlB = 0;
  // Smaller chips than the scope's, for time; the size goes by the ID
  chips = { dataflash: chip(0x10, 5), fpgaflash: chip(0x11, 9) };
  wip = 0; // status reads the data flash stays busy for
  flipAt = -1; // the data flash transaction in which one bit reads wrong
  hang = false; calls = 0;
  spc = false; // read protection: a debugger's flash read faults, and so does the flash size's (issue #15)
  idcode = 0x21040414; kb = 0x200;
  garbled = new Map<number, number[]>(); // address: what its next reads give instead

  constructor() {
    this.chips.fpgaflash.set([0xcc, 0x55, 0xaa, 0x33, 0xf0, 0, 0, 6, 0, 1, 0x4c, 0x35], 0x20);
    this.chips.fpgaflash.fill(0xff, 0, 0x20);
    fill(this.flash, 0, FLASH_SIZE, 7);
    put32(this.flash, 0, 0x2000fa68);
    put32(this.flash, 4, BOOT_ENTRY | 1);
    const app = STAGE0_BASE - FLASH; // a "stock" app: vectors into the app range, an erased tail
    put32(this.flash, app, 0x2000a000);
    put32(this.flash, app + 4, 0x0800d101);
    this.flash.fill(0xff, 0x7b760, 0x7d000);
    this.flash.fill(0xff, 0x40000, 0x40400);
    this.flash.set([0x13, 0x5f, 0xc5, 0x5c, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 0xff, 0xff], 0x7d000);
    this.flash.set([...new TextEncoder().encode('V8.8.0'), 0, 0], 0x7d814);
    this.flash.set([...new TextEncoder().encode('HDS2-25-2S_1'), 0, 0], 0x7d83c);
  }

  // The RAM code's run: only spicode.ts, only in a safe session, with its bus's pins set up
  private runRam() {
    const bus = [DATA_FLASH, FPGA_FLASH].find((b) => b.code.every((x, i) => this.ram[i] === x));
    if (!bus) throw new Error('unknown code in RAM');
    if (this.xpsr !== 0x01000000) throw new Error('xPSR: Thumb bit or IT state');
    this.ready('SPI transaction');
    if (bus === FPGA_FLASH && (!(this.apb1 & 0x4000) || this.ctl1B !== 0xb4b34444 || !(this.octlB & 0x1000))) throw new Error("SPI1's pins or clock");
    this.event(bus.name);
    this.calls++;
    if (this.hang) return;
    const [tx, n, rx, len] = this.regs, mem = this.chips[bus.name];
    const c = Array.from(this.ram.subarray(tx - 0x20000000, tx - 0x20000000 + n));
    const out = this.ram.subarray(rx - 0x20000000, rx - 0x20000000 + len);
    if (out.length !== len) throw new Error('past the RAM');
    if (n === 1 && c[0] === 5) out.fill(bus === DATA_FLASH && this.wip-- > 0 ? 1 : 0);
    else if (n === 1 && c[0] === 0x9f) out.set([0xc8, 0x40, Math.log2(mem.length)]);
    else if (n === 4 && c[0] === 3) out.set(mem.subarray((c[1] << 16) | (c[2] << 8) | c[3]).subarray(0, len));
    else throw new Error(`SPI command ${c}: only status, ID and read`);
    if (this.calls === this.flipAt) out[77] ^= 4;
    this.halted = true;
    this.cHalt = true;
    this.pc = SPI_CODE + 0x48;
  }

  pa1High = () => (this.rcu & 4) !== 0 && ((this.gpioCtl0 >> 4) & 0xf) === 0x3 && (this.octl & 2) !== 0;
  private event(e: string) { if (this.events.at(-1) !== e) this.events.push(e); }

  // The session must be complete before the FMC erases or programs
  private ready(what: string) {
    if (!this.halted) throw new Error(`${what} while the core runs`);
    if (!(this.dbgmcu & 0x100)) throw new Error(`${what} without the watchdog held`);
    if (!this.pa1High()) throw new Error(`${what} without PA1 high`);
    if (!(this.special & 1)) throw new Error(`${what} without PRIMASK`);
  }

  private inApp(a: number, n: number, what: string) {
    if (a < STAGE0_BASE || a + n > FLASH_END) throw new Error(`${what} at 0x${a.toString(16)}: outside the app range`);
  }

  read32(a: number): number {
    if (this.spc && ((a >= FLASH && a < FLASH + FLASH_SIZE) || a === 0x1ffff7e0)) throw new Error('flash read on a read-protected MCU');
    if (a >= FLASH && a < FLASH + FLASH_SIZE) return get32(this.flash, a - FLASH);
    if (a >= 0x1ffff7e8 && a < 0x1ffff7f4) return UID[(a - 0x1ffff7e8) / 4];
    if (a >= 0x20000000 && a < 0x20010000) return get32(this.ram, a - 0x20000000);
    if (a >= 0x1ffff800 && a < 0x1ffff810) return 0x00ff5aa5 + a;
    switch (a) {
      case 0x4002201c: if (this.garbled.get(a)?.length) return this.garbled.get(a)!.shift()!; return this.spc ? 0x03fffffe : 0x03fffffc;
      case 0x4002101c: return this.apb1;
      case 0x40010c04: return this.ctl1B;
      case 0x1ffff7e0: return (0xffff0000 | this.kb) >>> 0;
      case 0xe0042000: if (this.garbled.get(a)?.length) return this.garbled.get(a)!.shift()!; return this.idcode;
      case 0xe0042004: return this.dbgmcu;
      case 0xe000edf0: return (this.debugen ? 1 : 0) | (this.cHalt ? 2 : 0) | (1 << 16) | (this.halted ? 1 << 17 : 0);
      case 0xe000edf8: return this.dcrdr;
      case 0xe000edfc: return this.demcr;
      case 0x40021018: return this.rcu;
      case 0x40010800: return this.gpioCtl0;
      case 0x40022010: return this.ctl;
      case 0x4002200c: {
        const busy = this.busy > 0 ? 1 : 0;
        if (this.busy > 0) this.busy--;
        return this.stat | busy;
      }
    }
    throw new Error(`unexpected read 0x${a.toString(16)}`);
  }

  write(a: number, v: number, size: 2 | 4) {
    this.writes++;
    if (a >= FLASH && a < FLASH + FLASH_SIZE) return this.program(a, v, size);
    if (size !== 4) throw new Error(`halfword write to 0x${a.toString(16)}`);
    if (a >= 0x20000000 && a < 0x20010000) {
      if (!this.halted) throw new Error('RAM written while the firmware runs');
      return put32(this.ram, a - 0x20000000, v);
    }
    switch (a) {
      case 0x4002101c: this.apb1 = v; return;
      case 0x40010c04: this.ctl1B = v; return;
      case 0x40010c10: this.octlB = (this.octlB | (v & 0xffff)) & ~(v >>> 16); return;
      case 0xe000edf0: return this.dhcsr(v);
      case 0xe000edf4: return this.dcrsr(v);
      case 0xe000edf8: this.dcrdr = v; return;
      case 0xe000edfc: this.demcr = v; return;
      case 0xe000ed0c: return this.aircr(v);
      case 0xe0042004: this.dbgmcu = v; if (v & 0x100) this.event('fwdgt-hold'); return;
      case 0x40021018: this.rcu = v; return;
      case 0x40010800: this.gpioCtl0 = v; return;
      case 0x40010810: this.octl = (this.octl | (v & 0xffff)) & ~(v >>> 16); if (this.pa1High()) this.events.push('pa1-high'); return;
      case 0x40003000: if (v !== 0xaaaa) throw new Error('FWDGT_CTL: not a reload'); this.feeds++; return;
      case 0x40022004: return this.unlock(v);
      case 0x4002200c: this.stat &= ~(v & 0x34); return;
      case 0x40022014: this.addr = v; return;
      case 0x40022010: return this.fmcCtl(v);
    }
    throw new Error(`unexpected write 0x${a.toString(16)} = 0x${v.toString(16)}`);
  }

  private dhcsr(v: number) {
    if (v >>> 16 !== 0xa05f) throw new Error('DHCSR without DBGKEY');
    this.debugen = (v & 1) !== 0;
    this.cHalt = (v & 2) !== 0;
    if (this.cHalt && !this.halted) { this.halted = true; this.event('halt'); if (!(this.dbgmcu & 0x100)) this.unheld++; }
    if (!this.cHalt && this.halted) {
      if (this.pc === SPI_CODE) this.runRam();
      else this.event('run');
      this.halted = this.cHalt;
    }
  }

  private dcrsr(v: number) {
    if (!this.halted) throw new Error('core register access while running');
    const sel = v & 0x7f, write = (v & 0x10000) !== 0;
    if (sel < 4 && write) { this.regs[sel] = this.dcrdr; return; }
    if (sel === 16) { if (write) this.xpsr = this.dcrdr; else this.dcrdr = this.xpsr; return; }
    if (sel === 15 && write && this.dcrdr === SPI_CODE) { this.pc = SPI_CODE; return; }
    if (sel !== 15 && sel !== 0x14) throw new Error(`core register ${sel}`);
    if (write && sel === 0x14) { this.special = this.dcrdr; if (v & 1 || this.dcrdr & 1) this.event('primask'); }
    else if (write) throw new Error('PC written');
    else this.dcrdr = sel === 15 ? this.pc : this.special;
  }

  private aircr(v: number) {
    if (v >>> 16 !== 0x05fa) throw new Error('AIRCR without VECTKEY');
    if (v & 4) throw new Error('SYSRESETREQ: a system reset drops PA1 and powers the scope off');
    if (!(v & 1)) throw new Error(`AIRCR 0x${v.toString(16)}`);
    if (!this.halted) throw new Error('VECTRESET while running (UNPREDICTABLE)');
    this.special = 0;
    this.pc = BOOT_ENTRY;
    this.halted = this.cHalt || (this.demcr & 1) !== 0;
    this.events.push(this.demcr & 1 ? 'vectreset-halt' : 'vectreset');
  }

  private unlock(v: number) {
    if (this.key === 0 && v === 0x45670123) this.key = 1;
    else if (this.key === 1 && v === 0xcdef89ab) { this.key = 0; this.locked = false; this.ctl &= ~0x80; this.event('unlock'); }
    else throw new Error('FMC key sequence wrong: locked until reset');
  }

  private fmcCtl(v: number) {
    if (this.locked) throw new Error('FMC_CTL0 written while locked');
    if (v & ~0xc3) throw new Error(`FMC_CTL0 0x${v.toString(16)}: mass erase or option bytes`);
    this.ctl = v;
    if (v & 0x80) { this.locked = true; this.event('lock'); return; }
    if (!(v & 0x40)) return;
    if (!(v & 2)) throw new Error('START without PER');
    this.ready('erase');
    const p = this.addr - (this.addr % FLASH_PAGE);
    this.inApp(p, FLASH_PAGE, 'erase');
    if (p !== this.skipErase) this.flash.fill(0xff, p - FLASH, p - FLASH + FLASH_PAGE);
    this.busy = 3;
    this.event('erase');
  }

  private program(a: number, v: number, size: 2 | 4) {
    if (size !== 2) throw new Error('word write to flash');
    if (this.locked || !(this.ctl & 1)) throw new Error('flash write without PG');
    if (this.busy) throw new Error('flash write while BUSY');
    this.ready('program');
    this.inApp(a, 2, 'program');
    const o = a - FLASH;
    if ((this.flash[o] | (this.flash[o + 1] << 8)) !== 0xffff) { this.stat |= 0x4; return; } // PGERR
    const h = a === this.corruptAt ? v ^ 0x10 : v;
    this.flash[o] = h & 0xff;
    this.flash[o + 1] = h >> 8;
    this.busy = 1;
    this.event('program');
  }
}

// --- the fake CMSIS-DAP v2 probe in front of it
class FakeProbe implements Transport {
  t: FakeGd32;
  packetSize: number;
  packetCount: number;
  replies: Uint8Array[] = [];
  seq: string[] = [];
  connected = false; select = 0; ctrl = 0; csw = 0; tar = 0; mask = 0xffffffff; matchRetry = 0; hz = 0;

  constructor(t: FakeGd32, packetSize = 64, packetCount = 2) {
    this.t = t;
    this.packetSize = packetSize;
    this.packetCount = packetCount;
  }

  async write(p: Uint8Array) {
    if (p.length > this.packetSize) throw new Error('command longer than a packet');
    if (this.replies.length >= this.packetCount) throw new Error('more commands in flight than the packet count');
    const r = this.handle(p);
    if (r.length > this.packetSize) throw new Error('reply longer than a packet');
    this.replies.push(Uint8Array.from(r));
  }

  async read(max: number) {
    const r = this.replies.shift();
    if (!r) throw new Error('read with no command pending');
    if (r.length > max) throw new Error('reply longer than the read');
    return r;
  }

  async close() {}

  private swdUp = () => this.seq.join(' ').includes('ones56 e79e ones56');

  private handle(p: Uint8Array): number[] {
    const u32 = (o: number) => (p[o] | (p[o + 1] << 8) | (p[o + 2] << 16) | (p[o + 3] << 24)) >>> 0;
    switch (p[0]) {
      case 0x00: {
        const info: Record<number, number[]> = {
          0xff: [this.packetSize & 0xff, this.packetSize >> 8], 0xfe: [this.packetCount], 0xf0: [0x01],
          0x02: [...new TextEncoder().encode('Debugprobe on Pico (CMSIS-DAP)'), 0], 0x04: [...new TextEncoder().encode('2.1.0'), 0],
        };
        const d = info[p[1]] ?? [];
        return [0, d.length, ...d];
      }
      case 0x02: this.connected = p[1] === 1; return [2, this.connected ? 1 : 0];
      case 0x03: this.connected = false; return [3, 0];
      case 0x04: this.matchRetry = p[4] | (p[5] << 8); return [4, 0];
      case 0x11: this.hz = u32(1); return [0x11, 0];
      case 0x13: return [0x13, 0];
      case 0x08: return [8, 0];
      case 0x12: {
        const bits = p[1] || 256, data = Array.from(p.subarray(2));
        this.seq.push(bits === 56 && data.every((b) => b === 0xff) ? 'ones56' : bits === 16 && data[0] === 0x9e && data[1] === 0xe7 ? 'e79e' : `seq${bits}`);
        return [0x12, 0];
      }
      case 0x05: return this.transfer(p, u32);
      case 0x06: return this.block(p);
      case 0x0a: throw new Error('DAP_ResetTarget: nRESET powers the scope off');
      case 0x10: throw new Error('DAP_SWJ_Pins: nRESET powers the scope off');
    }
    throw new Error(`unknown DAP command 0x${p[0].toString(16)}`);
  }

  // One SWD transfer: [ack, data]
  private xfer(req: number, v: number): [number, number] {
    if (!this.connected || !this.swdUp()) return [7, 0];
    const a = req & 0xc, read = (req & 2) !== 0;
    if (!(req & 1)) {
      if (read && a === 0) return [1, 0x2ba01477];
      if (read && a === 4) return [1, this.ctrl | ((this.ctrl & 0x50000000) << 1)];
      if (!read && a === 8) { this.select = v; return [1, 0]; }
      if (!read && a === 4) { this.ctrl = v; return [1, 0]; }
      if (!read && a === 0) return [1, 0];
      throw new Error(`DP access ${req}`);
    }
    if ((this.ctrl & 0x50000000) !== 0x50000000) return [4, 0]; // FAULT: not powered
    const reg = ((this.select >> 4) & 0xf) * 16 + a;
    if (reg === 0xfc && read) return [1, 0x24770011];
    if (reg === 0x00) { if (read) return [1, this.csw]; this.csw = v; return [1, 0]; }
    if (reg === 0x04) { if (read) return [1, this.tar]; this.tar = v >>> 0; return [1, 0]; }
    if (reg !== 0x0c) throw new Error(`AP register 0x${reg.toString(16)}`);
    const size = this.csw & 7, at = this.tar;
    let out = 0;
    if (read) {
      if (size !== 2) throw new Error('non-word read');
      out = this.t.read32(at);
    } else if (size === 1) this.t.write(at, (v >>> ((at & 2) * 8)) & 0xffff, 2);
    else if (size === 2) this.t.write(at, v, 4);
    else throw new Error('byte write');
    if ((this.csw & 0x30) === 0x10) {
      const next = at + (size === 1 ? 2 : 4);
      if ((next & ~0x3ff) !== (at & ~0x3ff) && (next & 0x3ff) !== 0) throw new Error('TAR auto-increment across 1 KB');
      this.tar = (at & ~0x3ff) | (next & 0x3ff); // wraps inside its 1 KB block, as many AHB-APs
    }
    return [1, out];
  }

  private transfer(p: Uint8Array, u32: (o: number) => number): number[] {
    const n = p[2], data: number[] = [];
    let o = 3, done = 0, status = 1;
    for (; done < n; done++) {
      const req = p[o++];
      if (req & 0x20) { this.mask = u32(o); o += 4; continue; }
      if (req & 0x10) {
        const want = u32(o);
        o += 4;
        let tries = 0, ack: number, v: number;
        do [ack, v] = this.xfer(req, 0); while (ack === 1 && ((v & this.mask) >>> 0) !== want && tries++ < this.matchRetry);
        if (ack !== 1) { status = ack; break; }
        if (((v & this.mask) >>> 0) !== want) { status = 0x11; break; }
        continue;
      }
      const v = req & 2 ? 0 : u32(o);
      if (!(req & 2)) o += 4;
      const [ack, got] = this.xfer(req, v);
      if (ack !== 1) { status = ack; break; }
      if (req & 2) data.push(got & 0xff, (got >>> 8) & 0xff, (got >>> 16) & 0xff, got >>> 24);
    }
    return [5, done, status, ...data];
  }

  private block(p: Uint8Array): number[] {
    const n = p[2] | (p[3] << 8), req = p[4], data: number[] = [];
    if (req !== 0x0f) throw new Error('block: reads of DRW only');
    let done = 0, status = 1;
    for (; done < n; done++) {
      const [ack, got] = this.xfer(req, 0);
      if (ack !== 1) { status = ack; break; }
      data.push(got & 0xff, (got >>> 8) & 0xff, (got >>> 16) & 0xff, got >>> 24);
    }
    return [6, done & 0xff, done >> 8, status, ...data];
  }
}

// --- images
function loaderSlot(base: number, version: number, size = SLOT_SIZE) { // V1 slots: 0xc000
  const s = new Uint8Array(size).fill(0xff), length = 0x600, header = size - FLASH_PAGE;
  fill(s, 8, length, version);
  put32(s, 0, 0x2000fff0);
  put32(s, 4, base + 0x201);
  put32(s, LOADER_TAG_OFF, LOADER_TAG_MAGIC);
  put32(s, LOADER_TAG_OFF + 4, version);
  const crc = crc32(s.subarray(0, length));
  [SLOT_MAGIC, version, length, crc, ~(SLOT_MAGIC ^ version ^ length ^ crc)].forEach((v, i) => put32(s, header + 4 * i, v));
  return s;
}

function installImage() {
  const d = new Uint8Array(COMMIT_PAGE + 16 - STAGE0_BASE).fill(0xff);
  fill(d, 8, 0x500, 1); // stage 0
  put32(d, 0, 0x2000fff0);
  put32(d, 4, STAGE0_BASE + 0x41);
  put32(d, STAGE0_TAG_OFF, STAGE0_TAG_MAGIC);
  put32(d, STAGE0_TAG_OFF + 4, STAGE0_VERSION);
  const app = APP_BASE - STAGE0_BASE, length = 0x9002;
  fill(d, app + 8, app + length, 3);
  d.fill(0xff, app + 0x2000, app + 0x2400); // erased halfwords are skipped, and must still verify
  put32(d, app, 0x2000fff0);
  put32(d, app + 4, APP_BASE + 0x141);
  d.set(loaderSlot(SLOT_A_BASE, 17), SLOT_A_BASE - STAGE0_BASE);
  d.set(loaderSlot(SLOT_B_BASE, 16), SLOT_B_BASE - STAGE0_BASE);
  const crc = crc32(d.subarray(app, app + length));
  [COMMIT_MAGIC, length, crc, ~(COMMIT_MAGIC ^ length ^ crc)].forEach((v, i) => put32(d, COMMIT_PAGE - STAGE0_BASE + 4 * i, v));
  return d;
}

const quiet = { log: () => {}, progress: () => {} };

async function session(t: FakeGd32, packetSize = 64, packetCount = 2) {
  const probe = new FakeProbe(t, packetSize, packetCount);
  const dap = new Dap(probe);
  await dap.init();
  const sw = new Swd(dap);
  await sw.connect(SWD_HZ);
  return { probe, dap, sw };
}

const range = (b: Uint8Array, from: number, to: number) => b.slice(from - FLASH, to - FLASH);
const order = (events: string[], want: string[]) => {
  let at = -1;
  for (const w of want) {
    const i = events.indexOf(w, at + 1);
    assert.ok(i > at, `${w} after ${want.slice(0, want.indexOf(w)).join(', ')} in ${events.join(' ')}`);
    at = i;
  }
};

// --- the guard at its edges
assert.equal(guard(0x0800c7fe, 2, 2)?.startsWith('refused'), true); check();
assert.equal(guard(0x0800c800, 2, 2), null); check();
assert.equal(guard(0x0807cffe, 2, 2), null); check();
assert.equal(guard(0x0807cfff, 1, 1), null); check();
assert.equal(guard(0x0807cfff, 2, 2)?.startsWith('refused'), true); check(); // unaligned
assert.equal(guard(0x0807d000, 2, 2)?.startsWith('refused'), true); check();
assert.equal(guard(0x0807cffe, 4, 2)?.startsWith('refused'), true); check(); // overlaps the per-unit pages
assert.equal(guard(0x0800c7fe, 4, 2)?.startsWith('refused'), true); check(); // overlaps the bootloader
assert.equal(guard(0x0800c000, FLASH_PAGE, FLASH_PAGE)?.startsWith('refused'), true); check();
assert.equal(guard(0x0800c800, FLASH_PAGE, FLASH_PAGE), null); check();
assert.equal(guard(0x0807c800, FLASH_PAGE, FLASH_PAGE), null); check();
assert.equal(guard(0x0807d000, FLASH_PAGE, FLASH_PAGE)?.startsWith('refused'), true); check();
assert.equal(guard(0x0800cc00, FLASH_PAGE, FLASH_PAGE)?.startsWith('refused'), true); check(); // not a page start
assert.equal(guard(STAGE0_BASE, FLASH_END - STAGE0_BASE, 2), null); check();
assert.equal(guard(STAGE0_BASE, FLASH_END - STAGE0_BASE + 2, 2)?.startsWith('refused'), true); check();
assert.equal(guard(0x0800c800, 0, 2)?.startsWith('refused'), true); check();

// --- install.bin checks (mcuflash.py check_install's messages)
const img = installImage();
assert.deepEqual(checkInstall(img), []); check();
assert.match(checkInstall(img.subarray(0, 1000))[0], /^1000 bytes; an install image is 458768/); check();
{
  const v1 = new Uint8Array(img.length).fill(0xff);
  v1.set(loaderSlot(0x0800d000, 9, 0xc000), 0x0800d000 - STAGE0_BASE);
  v1.set(loaderSlot(0x08019000, 9, 0xc000), 0x08019000 - STAGE0_BASE);
  assert.match(checkInstall(v1)[0], /first layout \(V1\)/); check();
  const noA = img.slice();
  noA[SLOT_A_BASE - STAGE0_BASE + 0x300] ^= 1; // CRC no longer matches
  assert.deepEqual(checkInstall(noA), ['loader slot A is not a valid loader slot']); check();
  const noLoaders = noA.slice();
  noLoaders[SLOT_B_BASE - STAGE0_BASE + 0x300] ^= 1;
  assert.deepEqual(checkInstall(noLoaders).slice(-2), ['loader slot B is not a valid loader slot', 'no valid loader slot: stage 0 would have nothing to start']); check();
  const noTag = img.slice();
  put32(noTag, STAGE0_TAG_OFF, 0xffffffff);
  assert.match(checkInstall(noTag)[0], /^stage 0: no stage 0 version tag of 3 at page offset 0x7f0/); check();
  const v2Tag = img.slice();
  put32(v2Tag, STAGE0_TAG_OFF + 4, 2); // layout V2: its stage 0 judges the 48 KB slots
  assert.match(checkInstall(v2Tag)[0], /^stage 0: no stage 0 version tag of 3/); check();
  const badApp = img.slice();
  badApp[APP_BASE - STAGE0_BASE + 0x100] ^= 1;
  assert.deepEqual(checkInstall(badApp), ['no intact main image with a matching commit record']); check();
  const appOnly = new Uint8Array(img.length).fill(0xff);
  appOnly.set(img.subarray(APP_BASE - STAGE0_BASE, SLOT_A_BASE - STAGE0_BASE), APP_BASE - STAGE0_BASE);
  assert.equal(checkInstall(appOnly).length, 6); check(); // stage 0 twice, slot A, slot B, no loader, no commit
}
assert.equal(checkDump(new Uint8Array(FLASH_SIZE)), null); check();
assert.match(checkDump(new Uint8Array(0x70800))!, /expected a full 512 KB dump/); check();

// --- the DAP layer never sends a reset
{
  const dap = new Dap(new FakeProbe(new FakeGd32()));
  await assert.rejects(dap.command(Uint8Array.of(0x0a)), /never sent/); check();
  await assert.rejects(dap.command(Uint8Array.of(0x10, 0, 0, 0, 0, 0, 0)), /never sent/); check();
}

// --- connect and identify, read only
const t = new FakeGd32();
const before = t.flash.slice();
{
  const { sw, probe } = await session(t);
  assert.equal(probe.hz, SWD_HZ); check();
  assert.equal(sw.dpidr, 0x2ba01477); check();
  const id = await identify(sw);
  assert.equal(id.uid, UID_TEXT); check();
  assert.match(id.app, /Owon stock/); check();
}

// --- contact: the watchdog held and fed first; a core the probe stopped runs again, an unfinished write stays halted
{
  const runs = new FakeGd32();
  assert.equal(await contact((await session(runs)).sw, quiet), 'running'); check();
  assert.deepEqual(runs.events, ['fwdgt-hold']); check();
  assert.equal(runs.feeds, 1); check();

  const stopped = new FakeGd32(); // as yapicoprobe leaves it: DHCSR 0x00030003, somewhere in the firmware
  stopped.halted = stopped.cHalt = stopped.debugen = true;
  const said: string[] = [];
  assert.equal(await contact((await session(stopped)).sw, { ...quiet, log: (s) => said.push(s) }), 'resumed'); check();
  assert.deepEqual(stopped.events, ['fwdgt-hold', 'run']); check();
  assert.ok(stopped.feeds >= 1 && !stopped.halted && stopped.dbgmcu & 0x100); check();
  assert.match(said.join('\n'), /halted/); check();
  stopped.halted = stopped.cHalt = true;
  stopped.special = 1; // a critical section: still the firmware, so it runs on
  assert.equal(await contact((await session(stopped)).sw, quiet), 'resumed'); check();

  const unsafe: [string, (u: FakeGd32) => void][] = [
    ['our write session', (u) => { u.pc = BOOT_ENTRY; u.special = 1; }],
    ['code in RAM', (u) => { u.pc = 0x20000040; }],
    ['no app to run', (u) => { u.flash.fill(0xff, STAGE0_BASE - FLASH, FLASH_END - FLASH); }],
  ];
  for (const [what, set] of unsafe) {
    const u = new FakeGd32();
    u.halted = u.cHalt = u.debugen = true;
    set(u);
    assert.equal(await contact((await session(u)).sw, quiet), 'halted', what); check();
    assert.ok(u.halted && !u.events.includes('run') && u.feeds === 1 && u.dbgmcu & 0x100, what); check();
  }
}

// --- a core the probe stopped on another MCU: as swd_guard.tcl may_run (test_swd_guard.py), it runs again, but for an
// unfinished write on the 1 MB board; the install by probe refuses each all the same
for (const [what, idcode, kb, pc, special, app, runs] of [
  ['1 MB, its bootloader', 0x21040430, 1024, 0x08003456, 0, true, true], ['1 MB, flash bank 1', 0x21040430, 1024, 0x08090000, 0, true, true],
  ['1 MB, an unfinished write', 0x21040430, 1024, BOOT_ENTRY, 1, true, false], ['1 MB, no app', 0x21040430, 1024, 0x08003456, 0, false, false],
  ['1 MB, code in RAM', 0x21040430, 1024, 0x20000040, 0, true, false], ['an unknown MCU', 0x20036410, 128, 0x08003456, 0, true, true],
] as const) {
  const u = new FakeGd32();
  [u.idcode, u.kb, u.pc, u.special] = [idcode, kb, pc, special];
  u.halted = u.cHalt = u.debugen = true;
  u.flash.fill(0xff, STAGE0_BASE - FLASH, FLASH_END - FLASH);
  if (app) put32(u.flash, STAGE0_BASE_1M - FLASH, 0x2000a000); // Owon's app starts a page further on than on ours
  const { sw: s } = await session(u);
  assert.equal(await contact(s, quiet), runs ? 'resumed' : 'halted', what); check();
  assert.deepEqual([u.halted, u.events], [!runs, runs ? ['fwdgt-hold', 'run'] : ['fwdgt-hold']], what); check();
  await assert.rejects(identify(s), /not the scope's GD32F303/, what); check();
}

// --- one garbled read, of the device ID or of the protection, must not start an unfinished write
for (const [a, v] of [[0xe0042000, [0xffffffff]], [0x4002201c, [0xffffffff]], [0x4002201c, [0x03fffffc, 0xffffffff]]] as const) {
  const u = new FakeGd32();
  [u.pc, u.special] = [BOOT_ENTRY, 1];
  u.halted = u.cHalt = u.debugen = true;
  const { sw: s } = await session(u);
  // The device ID is read for the SPI read's address only with the PC in RAM: here first by mayRun
  u.garbled.set(a, [...v]);
  assert.equal(await contact(s, quiet), 'halted'); check();
  assert.deepEqual([u.halted, u.events], [true, ['fwdgt-hold']]); check();
}

// --- a read-protected MCU: refused by name before any flash read; one found halted (wherever its PC is) runs on, as with
// swd_guard.tcl (test_swd_guard.py)
for (const [halted, pc] of [[false, 0x08003456], [true, 0x08003456], [true, 0xfffffffe]] as const) {
  const u = new FakeGd32();
  u.spc = true;
  u.halted = u.cHalt = u.debugen = halted;
  u.pc = pc;
  const said: string[] = [];
  await assert.rejects(contact((await session(u)).sw, { ...quiet, log: (s) => said.push(s) }), /read-protected.*Nothing was written/); check();
  assert.deepEqual([said, u.events, u.halted], [[], halted ? ['fwdgt-hold', 'run'] : ['fwdgt-hold'], false]); check();
}

// --- backup: the whole flash, read twice, the sidecar's fields; nothing written, nothing halted
const { sw, dap } = await session(t);
const { flash, meta } = await backup(sw, quiet);
assert.deepEqual(flash, before); check();
assert.equal(t.writes, 0); check();
assert.deepEqual(t.events, []); check();
assert.equal(meta.uid, UID_TEXT); check();
assert.equal(meta.model, 'HDS2-25-2S_1'); check();
assert.equal(meta.version, 'V8.8.0'); check();
assert.equal(meta.param, '135fc55c0000000000000000ffffffff'); check();
assert.equal(meta.panel, Buffer.from(before.subarray(0x7d87c, 0x7d87e)).toString('hex')); check();
assert.equal(meta.sha256.length, 64); check();

{ // the probe stops the core during the read: it runs again at the end
  const late = new FakeGd32();
  const { sw: s } = await session(late);
  let n = 0;
  await backup(s, { log: () => {}, progress: () => { if (n++ === 5) late.halted = late.cHalt = true; } });
  assert.deepEqual(late.events, ['fwdgt-hold', 'run']); check();
}

// --- the full backup: both SPI flashes too, nothing in any flash changed, the bus given back, the firmware started over
{
  const u = new FakeGd32(), was = u.flash.slice(), phases = new Set<string>();
  u.wip = 3;
  const { sw: s } = await session(u);
  const { files, meta: m } = await fullBackup(s, { log: () => {}, progress: (p) => phases.add(p) });
  const by = Object.fromEntries(files.map((f) => [f.name, f.data]));
  assert.deepEqual(by['gd32f303-flash-a.bin'], was); check();
  assert.deepEqual(by['dataflash.bin'], u.chips.dataflash); check();
  assert.deepEqual(by['fpgaflash.bin'], u.chips.fpgaflash); check();
  assert.equal(by['gd32f303-optbytes.bin'].length, 16); check();
  assert.equal(new TextDecoder().decode(by.SHA256SUMS).split('\n')[0], `${m.sha256}  gd32f303-flash-a.bin`); check();
  assert.deepEqual(u.flash, was); check();
  order(u.events, ['fwdgt-hold', 'halt', 'pa1-high', 'dataflash', 'fpgaflash', 'pa1-high', 'vectreset', 'run']); check();
  assert.equal(u.events.at(-1), 'run'); check();
  assert.ok(!u.halted && !(u.demcr & 1) && u.ctl1B === 0x44444444 && u.unheld === 0); check();
  assert.deepEqual([...phases], ['read', 'dataflash', 'fpgaflash']); check();

  const dir = mkdtempSync(join(tmpdir(), 'zip-'));
  try { // as another program reads it, where Python is there
    const file = join(dir, 'x.zip');
    writeFileSync(file, zip('unit', files));
    const p = spawnSync('python3', ['-I', '-m', 'zipfile', '-e', file, dir], { encoding: 'utf8' });
    if (!p.error) {
      assert.equal(p.status, 0, p.stderr); check();
      for (const f of files) assert.deepEqual(new Uint8Array(readFileSync(join(dir, 'unit', f.name))), f.data);
      check();
    }
    // The bytes in spicode.ts are spi_xfer.S's
    for (const b of [DATA_FLASH, FPGA_FLASH]) {
      const defs = [['SPI', b.spi], ['GPIO', b.gpio], ['CSMASK', b.csmask]].map(([k, v]) => `--defsym=${k}=${v}`);
      const as = spawnSync('arm-none-eabi-as', [...defs, '-o', join(dir, 'x.o'), '../tools/re/spi_xfer.S'], { encoding: 'utf8' });
      if (as.error) continue; // not on the Pages runner
      assert.equal(as.status, 0, as.stderr);
      assert.equal(spawnSync('arm-none-eabi-objcopy', ['-O', 'binary', join(dir, 'x.o'), join(dir, 'x.bin')]).status, 0);
      assert.deepEqual(new Uint8Array(readFileSync(join(dir, 'x.bin'))), b.code); check();
    }
  } finally {
    rmSync(dir, { recursive: true });
  }
}
// Failures: the firmware starts over, the bus given back, no backup returned
for (const [what, set, why] of [
  ['a bit read wrong', (u) => { u.flipAt = 5; }, /dataflash: the two reads differ.*starts again/],
  ['no chip', (u) => { u.chips.fpgaflash = new Uint8Array(2); }, /fpgaflash: no believable flash ID.*starts again/],
] as [string, (u: FakeGd32) => void, RegExp][]) {
  const u = new FakeGd32();
  set(u);
  await assert.rejects(fullBackup((await session(u)).sw, quiet), why, what); check();
  assert.ok(!u.halted && u.events.at(-1) === 'run' && u.ctl1B === 0x44444444, what); check();
}
{ // code that never ends: stopped after its time, and started over
  const u = new FakeGd32();
  u.hang = true;
  await assert.rejects(fullBackup((await session(u)).sw, quiet), /code in RAM: timeout.*starts again/); check();
  assert.ok(!u.halted && u.events.at(-1) === 'run'); check();
}
// The page closed in the middle: the next contact starts the scope again, the FPGA's flash bus given back; also while the
// code was being written. A tool's code in RAM (a flash algorithm at the same address) stays halted
for (const [what, pc, code, ctl1B, want] of [
  ['in the FPGA read', SPI_CODE + 0x48, FPGA_FLASH.code, 0xb4b34444, 'resumed'],
  ['in the data flash read', SPI_CODE + 0x48, DATA_FLASH.code, 0x44444444, 'resumed'],
  ['the code half written', SPI_CODE, DATA_FLASH.code.subarray(0, 24), 0x44444444, 'resumed'],
  ['half written, not at its entry', SPI_CODE + 0x48, DATA_FLASH.code.subarray(0, 24), 0x44444444, 'halted'],
  ['other code', SPI_CODE, new Uint8Array(64).fill(0x5a), 0x44444444, 'halted'],
] as [string, number, Uint8Array, number, string][]) {
  const u = new FakeGd32();
  u.halted = u.cHalt = u.debugen = true;
  u.pc = pc;
  u.special = 1;
  u.ram.set(code);
  u.ctl1B = ctl1B;
  assert.equal(await contact((await session(u)).sw, quiet), want, what); check();
  if (want === 'halted') { assert.ok(u.halted && !u.events.includes('vectreset'), what); check(); continue; }
  order(u.events, ['fwdgt-hold', 'pa1-high', 'vectreset', 'run']); check();
  assert.equal(u.ctl1B, 0x44444444, what); check();
}
{ // no firmware to start again: nothing is halted
  const u = new FakeGd32();
  u.flash.fill(0xff, STAGE0_BASE - FLASH, FLASH_END - FLASH);
  await assert.rejects(fullBackup((await session(u)).sw, quiet), /no firmware on the scope/); check();
  assert.deepEqual(u.events, ['fwdgt-hold']); check();
}
for (const [model, want] of [['HDS242S_1', 'HDS242S-1A'], ['HDS25-2_1', 'HDS25-2-1A'], ['../x', 'x-1A'], ['', 'scope-1A']])
  { assert.equal(backupName({ model, uid: '1A' }, 'backup.zip'), `${want}-backup.zip`); check(); }
{ // the page's backup: everything where it can
  const u = new FakeGd32(), b = await pageBackup((await session(u)).sw, quiet);
  assert.ok(b.full?.files.some((f) => f.name === 'fpgaflash.bin') && b.why === ''); check();
}
for (const [what, set, why] of [ // else the MCU's flash alone, which lets an install go on
  ['no chip', (u) => { u.chips.fpgaflash = new Uint8Array(2); }, /no believable flash ID/],
  ['no firmware', (u) => { u.flash.fill(0xff, STAGE0_BASE - FLASH, FLASH_END - FLASH); }, /no firmware on the scope/],
] as [string, (u: FakeGd32) => void, RegExp][]) {
  const u = new FakeGd32();
  set(u);
  const was = u.flash.slice(), { sw: s } = await session(u), b = await pageBackup(s, quiet);
  assert.ok(b.full === null && why.test(b.why), what); check();
  assert.deepEqual(b.flash, was, what); check();
  await install(s, img, b.meta.uid, quiet);
  assert.deepEqual(u.flash.subarray(STAGE0_BASE - FLASH, STAGE0_BASE - FLASH + img.length), img, what); check();
}

// --- refusals: nothing halted, nothing erased
await assert.rejects(install(sw, img, null, quiet), /no backup of this unit/); check();
await assert.rejects(install(sw, img, '0123456789ABCDEF01234567', quiet), /not the one backed up/); check();
await assert.rejects(install(sw, img.subarray(0, 4096), UID_TEXT, quiet), /not a FreeHDS install image/); check();
{
  const v1 = new Uint8Array(img.length).fill(0xff);
  v1.set(loaderSlot(0x0800d000, 9, 0xc000), 0x0800d000 - STAGE0_BASE);
  v1.set(loaderSlot(0x08019000, 9, 0xc000), 0x08019000 - STAGE0_BASE);
  await assert.rejects(install(sw, v1, UID_TEXT, quiet), /first layout/); check();
}
// A stage 0 never goes in without loader slots it can start (mcuflash.py write-stage0's rule; here stage 0 is written only
// with both slots, by install): this layout's stage 0 over V2's 48 KB slots, over swapped slots, over none
for (const [what, slots] of [
  ['layout V2', [[0x08064800, loaderSlot(0x08064800, 20, 0xc000)], [0x08070800, loaderSlot(0x08070800, 20, 0xc000)]]],
  ['swapped', [[SLOT_A_BASE, loaderSlot(SLOT_B_BASE, 17)], [SLOT_B_BASE, loaderSlot(SLOT_A_BASE, 17)]]],
  ['none', []],
] as [string, [number, Uint8Array][]][]) {
  const other = img.slice();
  other.fill(0xff, SLOT_A_BASE - STAGE0_BASE, COMMIT_PAGE - STAGE0_BASE);
  for (const [base, s] of slots) other.set(s, base - STAGE0_BASE);
  await assert.rejects(install(sw, other, UID_TEXT, quiet), /no valid loader slot: stage 0 would have nothing to start/, what); check();
}
// Another model's record (the 100 and 200 MHz boards have another ADC), or none
for (const m of ['HDS2102S_LS', 'HDS2202S_LS', 'HDS2102S_1', 'HDS272SE_1', 'HDS272S', '']) {
  const o = 0x0807d83c - FLASH, old = t.flash.slice(o, o + 20);
  t.flash.fill(m ? 0 : 0xff, o, o + 20);
  t.flash.set(new TextEncoder().encode(m), o);
  await assert.rejects(install(sw, img, UID_TEXT, quiet), /does not run on this model/); check();
  t.flash.set(old, o);
}
for (const m of ['HDS2-25-2S_1', 'HDS242_1', 'HDS242S_1', 'HDS252S_1', 'HDS272_1', 'HDS272S_1']) { assert.match(m, new RegExp(MODEL_RE)); check(); }
assert.deepEqual(t.events, []); check();
assert.deepEqual(t.flash, before); check();

// --- install: the app range only, in mcuflash's order, verified before the core runs
{
  const phases = new Set<string>();
  await install(sw, img, UID_TEXT, { log: () => {}, progress: (p) => phases.add(p) });
  assert.deepEqual(range(t.flash, FLASH, STAGE0_BASE), range(before, FLASH, STAGE0_BASE)); check();
  assert.deepEqual(range(t.flash, FLASH_END, FLASH + FLASH_SIZE), range(before, FLASH_END, FLASH + FLASH_SIZE)); check();
  const want = new Uint8Array(FLASH_END - STAGE0_BASE).fill(0xff);
  want.set(img);
  assert.deepEqual(range(t.flash, STAGE0_BASE, FLASH_END), want); check();
  order(t.events, ['fwdgt-hold', 'halt', 'pa1-high', 'vectreset-halt', 'pa1-high', 'primask', 'unlock', 'erase', 'program', 'lock', 'vectreset', 'run']); check();
  assert.equal(t.events.at(-1), 'run'); check();
  assert.ok(!t.halted && !(t.demcr & 1)); check();
  assert.equal(t.unheld, 0); check(); // the watchdog was held before the core stopped
  assert.ok(t.feeds >= 15 + 1); check(); // per 16 pages erased and per 32 KB programmed
  assert.deepEqual([...phases].sort(), ['erase', 'program', 'verify']); check();
  const id = await identify(sw);
  assert.equal(id.app, `FreeHDS (stage 0 V${STAGE0_VERSION})`); check();
}

// --- a weak cell: the read back catches it, nothing runs, the FMC is locked, power stays held
{
  t.events = [];
  t.corruptAt = APP_BASE + 0x40;
  await assert.rejects(install(sw, img, UID_TEXT, quiet), /verify: 0x0800d040.*rerun to retry \(bootloader untouched/); check();
  assert.ok(!t.events.includes('run') && t.halted && t.locked && t.pa1High()); check();
  assert.equal(await contact(sw, quiet), 'halted'); check(); // connecting again leaves it for the retry
  t.corruptAt = -1;
  assert.deepEqual(range(t.flash, FLASH, STAGE0_BASE), range(before, FLASH, STAGE0_BASE)); check();
}

// --- an erase that did nothing: programming onto old bytes sets PGERR and stops the run
{
  t.events = [];
  t.skipErase = APP_BASE;
  await assert.rejects(install(sw, img, UID_TEXT, quiet), /FMC error, STAT0 0x4/); check();
  assert.ok(!t.events.includes('run') && t.halted && t.locked); check();
  t.skipErase = -1;
}

// --- restore: size, this unit's bootloader, then the dump's app range; a retry after a failure works
{
  await assert.rejects(restore(sw, before.subarray(0, 0x70800), UID_TEXT, quiet), /expected a full 512 KB dump/); check();
  const other = before.slice();
  other[0x1000] ^= 0xff;
  t.events = [];
  await assert.rejects(restore(sw, other, UID_TEXT, quiet), /bootloader differs/); check();
  assert.deepEqual(t.events, []); check();
  const c = await checkRestore(sw, before, quiet);
  assert.deepEqual([c.bootMatch, c.appMatch], [true, false]); check();
  await restore(sw, before, UID_TEXT, quiet);
  assert.deepEqual(t.flash, before); check();
  assert.equal(t.events.at(-1), 'run'); check();
  const again = await checkRestore(sw, before, quiet);
  assert.deepEqual([again.bootMatch, again.appMatch], [true, true]); check();
}
await dap.disconnect();

// --- larger packets, one in flight: the same result
{
  const t2 = new FakeGd32();
  const s2 = await session(t2, 512, 1);
  const b2 = await backup(s2.sw, quiet);
  assert.deepEqual(b2.flash, t2.flash); check();
  await install(s2.sw, img, b2.meta.uid, quiet);
  assert.deepEqual(range(t2.flash, STAGE0_BASE, STAGE0_BASE + img.length), img); check();
  assert.deepEqual(range(t2.flash, FLASH, STAGE0_BASE), range(b2.flash, FLASH, STAGE0_BASE)); check();
}

passed('swd');
