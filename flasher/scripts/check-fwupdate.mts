// Self-check for src/fw/update.ts (the FreeHDS update through the loader over USB) against a fake scope that hands
// over between main image and loader as FreeHDS src/loader/update.c does. Run: `npm run check`.
import assert from 'node:assert/strict';
import {
  APP_BASE, APP_MAX, checkImage, crc32, hex8, parseLayout, update, UpdateError, vectorsOk, type Opener, type Pipe,
} from '../src/fw/update.ts';
import { check, passed } from './count.mts';

let MAIN_IDN = 'FreeHDS,HDS25S,0123456789ABCDEF01234567,0.19.0';
const LOADER_IDN = 'FreeHDS,HDS25S,0123456789ABCDEF01234567,loader V17 slot A';

// A main image linked at APP_BASE: SP, reset vector inside, then filler
function image(len: number) {
  const img = new Uint8Array(len);
  for (let i = 8; i < len; i++) img[i] = (i * 31 + 7) & 0xff;
  new DataView(img.buffer).setUint32(0, 0x2000fff0, true);
  new DataView(img.buffer).setUint32(4, APP_BASE + 0x141, true);
  return img;
}

class FakeScope {
  side: 'main' | 'loader' | 'gone' = 'main';
  flash = new Uint8Array(0);
  length = 0;
  crc = 0;
  received = 0;
  state = 'IDLE';
  errors: string[] = [];
  dry = false;
  corrupt = false; // flips a byte as it is written: END? fails its CRC
  begins = 0;
  opens = 0;
  lines: string[] = [];

  private reenumerate(to: 'main' | 'loader') {
    this.side = 'gone';
    setTimeout(() => (this.side = to), 300);
  }

  answer(line: string): string | null {
    this.lines.push(line);
    const [head, arg = ''] = line.split(' ', 2);
    if (head === '*IDN?') return this.side === 'loader' ? LOADER_IDN : MAIN_IDN;
    if (head === ':SYSTem:ERRor?') return this.errors.shift() ?? '0,"No error"';
    if (this.side === 'main') {
      if (head === ':SYSTem:LOADer') this.reenumerate('loader');
      return null;
    }
    switch (head) {
      case ':LOADer:LAYout?': return `${APP_BASE.toString(16).toUpperCase()},${APP_MAX},3,${this.dry ? 1 : 0}`;
      case ':LOADer:STATus?': return `${this.state},${this.received},${this.length},""`;
      case ':LOADer:BEGin': {
        const [n, c] = arg.split(',');
        this.begins++;
        this.length = +n; this.crc = parseInt(c, 16); this.received = 0; this.state = 'RECEIVING';
        this.flash = new Uint8Array(this.length);
        return null;
      }
      case ':LOADer:DATA': {
        const [o, h] = arg.split(',');
        if (+o !== this.received || this.state !== 'RECEIVING') { this.state = 'FAILED'; this.errors.push('-200,"out of order"'); return null; }
        const bytes = Uint8Array.from(h.match(/../g)!, (x) => parseInt(x, 16));
        if (this.corrupt && this.received === 0) bytes[9] ^= 1;
        this.flash.set(bytes, this.received);
        this.received += bytes.length;
        return null;
      }
      case ':LOADer:END?': {
        const ok = this.received === this.length && crc32(this.flash) === this.crc && vectorsOk(this.flash);
        this.state = ok ? 'DONE' : 'FAILED';
        return ok ? 'OK' : 'error';
      }
      case ':LOADer:RUN':
        if (this.state === 'DONE') this.reenumerate('main');
        return null;
    }
    this.errors.push('-113,"Undefined header"');
    return null;
  }

  opener: Opener = async (waitMs) => {
    const end = Date.now() + waitMs;
    while (this.side === 'gone') {
      if (Date.now() > end) throw new Error('no FreeHDS scope on USB');
      await new Promise((r) => setTimeout(r, 50));
    }
    this.opens++;
    let replies: string[] = [], open = true;
    const pipe: Pipe = {
      write: async (line) => {
        if (!open || this.side === 'gone') throw new Error('USB link closed');
        const r = this.answer(line);
        if (r !== null) replies.push(r);
      },
      line: async (ms) => {
        const t = Date.now() + ms;
        while (!replies.length) {
          if (Date.now() > t) throw new Error('no reply');
          await new Promise((r) => setTimeout(r, 5));
        }
        return replies.shift()!;
      },
      drain: () => { replies = []; },
      close: async () => { open = false; },
    };
    return pipe;
  };
}

const quiet = { log: () => {}, progress: () => {} };

// --- the pure parts
assert.equal(hex8(crc32(new TextEncoder().encode('123456789'))), 'CBF43926'); check(); // zlib's CRC-32
assert.deepEqual(parseLayout('800D000,391168,3,0'), { base: APP_BASE, max: APP_MAX, number: 3, dry: false }); check();
assert.throws(() => parseLayout('error'), UpdateError); check();
const v3 = parseLayout(`800D000,${APP_MAX},3,0`);
assert.equal(checkImage(image(4096), v3), null); check();
assert.match(checkImage(image(4096), { ...v3, dry: true })!, /rehearsal/); check();
assert.match(checkImage(image(4096), { ...v3, number: 1 })!, /layout V1/); check();
assert.match(checkImage(image(4096), { ...v3, number: 2, max: 0x57800 })!, /layout V2.*oscupdate.*layout-v2-migration/); check(); // the move to V3 is not the flasher's
assert.match(checkImage(image(APP_MAX + 4), v3)!, /takes 8 to/); check();
const install = image(4096);
new DataView(install.buffer).setUint32(4, 0x0800c800 + 0x101, true); // stage 0's reset vector: install.bin
assert.match(checkImage(install, v3)!, /app\.bin, not install\.bin/); check();

// --- from the main image: into the loader, the image arrives whole, the main image runs again
{
  const s = new FakeScope(), img = image(10_001); // not a multiple of the 112-byte line
  let last = 0;
  const idn = await update(img, s.opener, { log: () => {}, progress: (d, t) => { assert.ok(d >= last && d <= t); last = d; } });
  assert.equal(idn, MAIN_IDN); check();
  assert.deepEqual(s.flash, img); check();
  assert.equal(s.side, 'main'); check();
  assert.equal(last, img.length); check();
  assert.ok(s.lines.every((l) => l.length + 1 <= 256), 'every line fits the loader\'s 256 characters'); check();}

// --- already in the loader (a cut-short update, F1 held at power-on)
{
  const s = new FakeScope();
  s.side = 'loader';
  assert.equal(await update(image(2048), s.opener, quiet), MAIN_IDN); check();
  assert.ok(!s.lines.includes(':SYSTem:LOADer')); check();
}

// --- refusals: nothing is begun
{
  const s = new FakeScope();
  await assert.rejects(update(install, s.opener, quiet), /install\.bin/); check();
  assert.equal(s.begins, 0); check();
  assert.equal(s.side, 'loader'); check(); // left in the loader: power-cycle or update again
  const d = new FakeScope();
  d.dry = true;
  await assert.rejects(update(image(2048), d.opener, quiet), /rehearsal/); check();
  assert.equal(d.begins, 0); check();
}

// --- any OpenOSC identity (a genuine unit, or 2026-12-11's brief form, reverted): refused before :SYSTem:LOADer
{
  const ours = MAIN_IDN;
  for (const idn of ['OpenOSC,DS1052,0123456789ABCDEF01234567,0.23.7',
                     'OpenOSC,DS1052,0123456789ABCDEF01234567,0.23.7+FreeHDS.0.19.0']) {
    const s = new FakeScope();
    MAIN_IDN = idn;
    await assert.rejects(update(image(2048), s.opener, quiet), /not a FreeHDS scope/); check();
    assert.ok(!s.lines.includes(':SYSTem:LOADer')); check();
  }
  MAIN_IDN = ours;
}

// --- a damaged image: END? fails, no RUN, the loader stays in charge; a second run succeeds
{
  const s = new FakeScope();
  s.corrupt = true;
  await assert.rejects(update(image(4096), s.opener, quiet), /end/); check();
  assert.ok(!s.lines.includes(':LOADer:RUN')); check();
  assert.equal(s.side, 'loader'); check();
  s.corrupt = false;
  assert.equal(await update(image(4096), s.opener, quiet), MAIN_IDN); check();
}

passed('fwupdate');
