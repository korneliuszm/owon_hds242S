// Self-check for src/fw/update.ts (the FreeHDS update through the loader over USB) and src/fw/fpga.ts (the FPGA image to
// the main image) against a fake scope that hands over between main image and loader as FreeHDS src/loader/update.c
// does, and stores and installs an FPGA image as src/gateware_scpi.c, gwstore.c and gwauto.c. Run: `npm run check`.
import assert from 'node:assert/strict';
import {
  APP_BASE_1M, APP_BASE_512K, APP_MAX_1M, APP_MAX_512K, checkImage, crc32, hex8, parseLayout, update, UpdateError, vectorsOk, type Opener, type Pipe, type Report,
} from '../src/fw/update.ts';
import { firmwareMap, fpgaPackage, sendAll, sortFiles, timing } from '../src/fw/fpga.ts';
import {
  fetchRelease, parseRelease, planUpdate, RELEASE_DIR, releaseEntry, releaseUpdateFiles, type Fetch,
} from '../src/fw/release.ts';
import { check, passed } from './count.mts';

let MAIN_IDN = 'FreeHDS,HDS25S,0123456789ABCDEF01234567,0.19.0';
const LOADER_IDN = 'FreeHDS,HDS25S,0123456789ABCDEF01234567,loader V17 slot A';

// A main image up to 0.24, linked at 0x0800D000 with no lead page: SP, reset vector inside, then filler
function image(len: number) {
  const img = new Uint8Array(len);
  for (let i = 8; i < len; i++) img[i] = (i * 31 + 7) & 0xff;
  new DataView(img.buffer).setUint32(0, 0x2000fff0, true);
  new DataView(img.buffer).setUint32(4, APP_BASE_512K + 0x141, true);
  return img;
}

// app.bin for both boards (src/lead.c): the 2 KB lead page, then LEN bytes of image linked at 0x0800D800 with its tag
function appBin(len: number) {
  const img = new Uint8Array(2048 + len).fill(0xff);
  for (let i = 0; i < len; i++) img[2048 + i] = (i * 29 + 3) & 0xff;
  const v = new DataView(img.buffer);
  for (const o of [0, 2048]) { v.setUint32(o, 0x2000fff0, true); v.setUint32(o + 4, 0x0800d800 + 0x125, true); }
  [0x4f534c50, 1, 0x0800d800].forEach((w, i) => v.setUint32(0x10 + 4 * i, w, true));
  [0x4f534154, 0x0800d800].forEach((w, i) => v.setUint32(2048 + 0x100 + 4 * i, w, true));
  return img;
}

// A header as the firmware matches it (scpi.c): each part in its short form (capitals) or whole, any case
function is(head: string, pattern: string): boolean {
  const q = pattern.endsWith('?');
  if (head.endsWith('?') !== q) return false;
  const h = head.replace(/^:|\?$/g, '').split(':'), p = pattern.replace(/^:|\?$/g, '').split(':');
  return h.length === p.length && p.every((part, i) => {
    const x = h[i].toUpperCase();
    return x === part.toUpperCase() || x === part.replace(/[a-z]/g, '');
  });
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
  base = APP_BASE_512K; // where its loader puts the main image; APP_BASE_1M: the HDS242S with 1 MB
  max = APP_MAX_512K;
  corrupt = false; // flips a byte as it is written: END? fails its CRC
  begins = 0;
  opens = 0;
  lines: string[] = [];

  epoch = 0; // a link opened before a re-enumeration stays dead, as WebUSB's
  private reenumerate(to: 'main' | 'loader', ms = 300, then = () => {}) {
    this.side = 'gone';
    this.epoch++;
    if (ms !== Infinity) setTimeout(() => { this.side = to; then(); }, ms);
  }

  // 0.21.1 restarts with an installed image at once (gwauto.c A_RELOAD): the link drops, the scope comes back after
  // backMs running it. dropAt: at the INST? that would say done, or at the command after it. 0.21.0 waits and answers
  gen: '0.21.0' | '0.21.1' = '0.21.1';
  backMs = 400;
  dropAt: 'busy' | 'done' = 'busy';
  restarts = 0;
  private restartNext = false;
  private restart() {
    this.restarts++;
    this.restartNext = false;
    this.reenumerate('main', this.backMs, () => { this.build = this.stored!.build; this.auto.text = ''; });
  }

  // The main image's FPGA image store and its own install (src/gateware_scpi.c, gwstore.c, gwauto.c)
  takesFpga = true;
  mapVersion = 1;
  store = { state: 'idle', len: 0, crc: 0, build: 0, version: 0, next: 0, polls: 0, why: '-', data: new Uint8Array(0) };
  stored: { len: number; crc: number; build: number; version: number; data: Uint8Array } | null = null;
  inst = { state: 'idle', target: 'stock', pct: 0, msg: '-' };
  auto = { held: false, text: '' };
  installs = 0;
  waitPolls = 2; // INST? asked before its install starts
  failWith = ''; // its install ends failed with this message
  busyBefore = 0; // INST? polls an earlier install still runs
  cutAt = -1; // the USB link breaks at this PUT line
  damageAt = -1; // this PUT line arrives damaged
  loseAt = -1; // this PUT? line gets no reply
  puts = 0;
  cut = false;
  get askedAfterDone() { return this.lines.slice(this.doneAt).filter((l) => is(l, ":SYSTem:GATEware:INSTall?")).length; } // after the last install ended

  private gateware(head: string, arg: string): string | null | undefined {
    const s = this.store;
    const err = () => { this.errors.push('-200,"Execution error"'); return 'error'; };
    if (is(head, ':SYSTem:GATEware:STORe?')) return this.stored ? `${this.stored.len},${hex8(this.stored.crc)},${hex8(this.stored.build)},${this.stored.version}` : 'none';
    if (is(head, ':SYSTem:GATEware:STORe:BEGin')) {
      const [len, crc, build, version] = arg.split(',');
      if (this.inst.state === 'busy') { err(); return null; }
      Object.assign(s, { state: 'busy', len: +len, crc: parseInt(crc, 16), build: parseInt(build, 16), version: +version, next: 0, polls: 0, why: '-' });
      s.data = new Uint8Array(s.len);
      this.stored = null; // its header's sector is erased first
      return null;
    }
    if (is(head, ':SYSTem:GATEware:STORe:PUT') || is(head, ':SYSTem:GATEware:STORe:PUT?')) {
      const n = this.puts++;
      if (n === this.cutAt) { this.cut = true; throw new Error('USB link closed'); }
      const [o, b64, crc] = arg.split(',');
      if (b64 !== undefined) {
        const d = new Uint8Array(Buffer.from(b64, 'base64'));
        if (n === this.damageAt) d[0] ^= 1;
        if (s.state === 'receiving' && +o === s.next && d.length <= 192 && d.length <= s.len - s.next && hex8(crc32(d)) === crc) {
          s.data.set(d, s.next);
          s.next += d.length;
        }
      }
      if (!head.endsWith('?')) return null;
      if (n === this.loseAt) return null;
      return s.state === 'receiving' ? String(s.next) : 'error';
    }
    if (is(head, ':SYSTem:GATEware:STORe:END')) {
      if (s.state !== 'receiving' || s.next !== s.len) { err(); return null; }
      s.state = 'busy';
      s.polls = 0;
      return null;
    }
    if (is(head, ':SYSTem:GATEware:STORe:STATe?')) {
      if (s.state === 'busy' && ++s.polls > 2) {
        if (s.next === 0) s.state = 'receiving'; // erased
        else if (crc32(s.data) !== s.crc) Object.assign(s, { state: 'failed', why: 'wrong CRC' });
        else {
          s.state = 'done';
          this.stored = { len: s.len, crc: s.crc, build: s.build, version: s.version, data: s.data };
          if (this.auto.held && this.auto.text === '') this.auto.held = false; // a newer image ends the choice, not an unreadable one
          if (!this.auto.held) this.auto.text = s.version !== this.mapVersion ? 'Image needs other firmware' : '';
          this.look(); // INST? keeps the last install's result, as gwinstall.c does
        }
      }
      const total = s.state === 'busy' && s.next === 0 ? 2 * 4096 + s.len : s.len;
      return `${s.state},${s.state === 'busy' ? s.polls * 4096 : s.next},${total},${s.next},${s.why}`;
    }
    if (is(head, ':SYSTem:GATEware:INSTall?')) {
      if (this.busyBefore > 0) { this.busyBefore--; return 'busy,freehds,50,-'; }
      const i = this.inst;
      if (this.pending && i.state !== 'busy' && --this.waitLeft < 0) {
        Object.assign(i, { state: 'busy', target: 'freehds', pct: 0, msg: '-' });
        this.pending = false;
        this.installs++;
      } else if (i.state === 'busy') {
        i.pct += 40;
        if (i.pct >= 100) {
          this.doneAt = this.lines.length;
          Object.assign(i, this.failWith ? { state: 'failed', msg: this.failWith } : { state: 'done', pct: 100, msg: 'FreeHDS image installed' });
          const reloads = !this.failWith && this.running === 'freehds';
          this.auto.text = this.failWith || (!reloads ? 'Switch off and on to finish'
            : this.gen === '0.21.0' ? 'Loads when the scope is idle' : 'Loads once nothing is saving');
          if (/send again/.test(this.failWith)) this.stored = null; // gws_forget
          if (reloads && this.gen === '0.21.1') {
            if (this.dropAt === 'busy') { this.restart(); throw new Error('USB link closed'); }
            this.restartNext = true;
          }
        }
      }
      return `${i.state},${i.target},${i.pct},${i.msg}`;
    }
    if (is(head, ':SYSTem:GATEware:AUTO?')) return `${this.auto.held ? 0 : 1},${this.auto.text || '-'}`;
    if (is(head, ':SYSTem:GATEware:INFO?')) return `C84015,${this.running},0,851968,786432,192`;
    if (is(head, ':DEBug:FPGA?')) return String(this.running !== 'freehds' ? 0 : +arg === 6 ? this.build & 0xffff : +arg === 7 ? this.build >>> 16 : 0);
    return undefined; // not the store's
  }
  // gwauto.c looks at a stored image: installs it unless held, for another map, or the FPGA runs it already (then silent)
  look() {
    this.waitLeft = this.waitPolls;
    const s = this.stored;
    this.pending = !!s && !this.auto.held && s.version === this.mapVersion && !(this.running === 'freehds' && this.build === s.build);
  }
  running: 'stock' | 'freehds' = 'freehds'; // what the FPGA runs
  build = 0x0badc0de; // our gateware's BUILD registers, when it runs: an older image of ours
  private pending = false;
  private doneAt = Infinity; // lines up to the last install's end
  private waitLeft = 0;

  answer(line: string): string | null {
    this.lines.push(line);
    if (this.restartNext) { this.restart(); throw new Error('USB link closed'); }
    const [head, arg = ''] = line.split(' ', 2);
    if (head === '*IDN?') return this.side === 'loader' ? LOADER_IDN : MAIN_IDN;
    if (is(head, ':SYSTem:ERRor?')) return this.errors.shift() ?? '0,"No error"';
    if (this.side === 'main') {
      if (head === ':SYSTem:LOADer') this.reenumerate('loader');
      const r = this.takesFpga ? this.gateware(head, arg) : undefined;
      if (r !== undefined) return r;
      if (head.endsWith('?')) { this.errors.push('-113,"Undefined header"'); return 'error'; } // as scpi.c
      return null;
    }
    switch (head) {
      case ':LOADer:LAYout?': return `${this.base.toString(16).toUpperCase()},${this.max},3,${this.dry ? 1 : 0}`;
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
        const ok = this.received === this.length && crc32(this.flash) === this.crc && vectorsOk(this.flash, this.base);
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
    const epoch = this.epoch;
    const pipe: Pipe = {
      write: async (line) => {
        if (!open || this.side === 'gone' || this.cut || epoch !== this.epoch) throw new Error('USB link closed');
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
assert.deepEqual(parseLayout('800D000,391168,3,0'), { base: APP_BASE_512K, max: APP_MAX_512K, number: 3, dry: false }); check();
assert.throws(() => parseLayout('error'), UpdateError); check();
const v3 = parseLayout(`800D000,${APP_MAX_512K},3,0`);
assert.equal(checkImage(image(4096), v3), null); check();
assert.match(checkImage(image(4096), { ...v3, dry: true })!, /rehearsal/); check();
assert.match(checkImage(image(4096), { ...v3, number: 1 })!, /layout V1/); check();
assert.match(checkImage(image(4096), { ...v3, number: 2, max: 0x57800 })!, /layout V2.*oscupdate.*layout-v2-migration/); check(); // the move to V3 is not the flasher's
assert.match(checkImage(image(APP_MAX_512K + 4), v3)!, /takes 8 to/); check();
const install = image(4096);
new DataView(install.buffer).setUint32(4, 0x0800c800 + 0x101, true); // stage 0's reset vector: install.bin
assert.match(checkImage(install, v3)!, /app\.bin, not install\.bin/); check();

// --- one app.bin for both boards: whole to a 512 KB one, without its lead page to the 1 MB one, which takes nothing else
{
  const m1 = parseLayout('0800D800,389120,3,0'), app = appBin(9000), old = image(9000);
  assert.deepEqual(m1, { base: APP_BASE_1M, max: APP_MAX_1M, number: 3, dry: false }); check();
  assert.equal(checkImage(app, v3), null); check();
  assert.equal(checkImage(app, m1), null); check();
  assert.equal(vectorsOk(app), true); check(); // the picker's look at a file
  assert.match(checkImage(app.subarray(2048), v3)!, /without its first 2048/); check();
  const broken = app.slice(), untagged = app.slice(), stage0 = old.slice();
  broken[0x10] ^= 1;
  untagged[2048 + 0x100] ^= 1;
  for (const f of [old, old.subarray(2048), app.subarray(2048), broken, untagged]) { assert.match(checkImage(f, m1)!, /1 MB MCU/); check(); }
  new DataView(stage0.buffer).setUint32(0x7f0, 0x4f535330, true); // stage0-1mb.bin, linked where the 512 KB boards have the main image
  assert.match(checkImage(stage0, v3)!, /probe/); check();
  assert.equal(checkImage(appBin(APP_MAX_1M), v3), null); check(); // the largest file is the same for both
  assert.equal(checkImage(appBin(APP_MAX_1M), m1), null); check();
  assert.match(checkImage(appBin(APP_MAX_1M + 4), v3)!, /takes 8 to/); check();
  assert.match(checkImage(appBin(APP_MAX_1M + 4), m1)!, /takes 8 to/); check();
  assert.match(checkImage(app, parseLayout('0800D800,401408,3'))!, /does not know/); check(); // the first 1 MB build (PR #11)
  const small = new FakeScope(), big = new FakeScope();
  big.base = APP_BASE_1M; big.max = APP_MAX_1M;
  assert.equal(await update(app, small.opener, quiet), MAIN_IDN); check();
  assert.deepEqual(small.flash, app); check();
  assert.equal(await update(app, big.opener, quiet), MAIN_IDN); check();
  assert.deepEqual(big.flash, app.slice(2048)); check();
  await assert.rejects(update(old, big.opener, quiet), /1 MB MCU/); check();
  assert.equal(big.begins, 1); check(); // nothing begun for the old file
  for (const f of [old, app]) { assert.equal(await update(f, small.opener, quiet), MAIN_IDN); check(); } // down and up again
}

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

// ===== The FPGA image (src/fw/fpga.ts) =====
Object.assign(timing, { reply: 100, settle: 10, poll: 10, busy: 10, erase: 5 });

// A file as tools/gateware.py pack makes it: the 64-byte header, then the image
function packed(len: number, version = 1, build = 0x1234abcd) {
  const img = Uint8Array.from({ length: len }, (_, i) => (i * 13 + 5) & 0xff);
  const out = new Uint8Array(64 + len), dv = new DataView(out.buffer);
  [0x5747534f, 1, len, crc32(img), build, version].forEach((w, i) => dv.setUint32(4 * i, w, true));
  dv.setUint32(60, crc32(out.subarray(0, 60)), true);
  out.set(img, 64);
  return out;
}
// A main image that drives FPGA register map MAP (src/gwinstall.h GWI_MAP_TEXT in its constants), or none
function firmware(map: number | null, len = 4096) {
  const img = image(len);
  if (map !== null) img.set(new TextEncoder().encode(`FPGA-MAP:${map}\0`), 1000);
  return img;
}
function reporter(extra: Partial<Report> = {}) {
  const out = { log: [] as string[], stages: [] as string[], last: [0, 0] };
  const r: Report = {
    log: (t) => out.log.push(t), progress: (d, t) => { out.last = [d, t]; }, stage: (s) => out.stages.push(s), ...extra,
  };
  return { out, r };
}
// Only the store's own commands and the two questions about the install: nothing that writes the FPGA's flash
const ALLOWED = /^:SYST:GATE:(INFO\?|STOR\?|STOR:BEG \S+|STOR:PUT\? \S+|STOR:PUT\?|STOR:END|STOR:STAT\?|INST\?|AUTO\?)$/;
// The scope holds FILE already, as a transfer left it, and has looked at it
function preload(s: FakeScope, file: Uint8Array) {
  const { img, build, version } = fpgaPackage(file);
  s.stored = { len: img.length, crc: crc32(img), build, version, data: img.slice() };
  s.look();
}
const storedOf =(s: FakeScope) => s.stored?.data ?? null;
const gateLines = (s: FakeScope) => s.lines.filter((l) => /GATE/i.test(l));
const fpga = packed(20_011), fpgaImg = fpga.subarray(64); // not a multiple of the 160-byte line

// --- the pure parts
{
  const pk = fpgaPackage(fpga);
  assert.deepEqual([pk.img.length, pk.build, pk.version], [20_011, 0x1234abcd, 1]); check();
  const body = fpga.slice(); body[100] ^= 1;
  assert.throws(() => fpgaPackage(body), /damaged FPGA image/); check();
  const head = fpga.slice(); head[20] = 2; // the map changed by hand: the header's own CRC fails
  assert.throws(() => fpgaPackage(head), /damaged FPGA image/); check();
  assert.throws(() => fpgaPackage(fpga.subarray(0, 64)), /damaged FPGA image/); check();
  assert.equal(firmwareMap(firmware(7)), 7); check();
  assert.equal(firmwareMap(firmware(null)), null); check();
  const app = firmware(1);
  assert.deepEqual(sortFiles([fpga, app]), { app, fpga }); check(); // the firmware first, whatever the order picked
  assert.throws(() => sortFiles([app, packed(100, 2)]), /drives FPGA map 1, the FPGA image has map 2/); check();
  assert.throws(() => sortFiles([firmware(null), fpga]), /takes no FPGA image/); check();
  assert.throws(() => sortFiles([app, app]), /one of each/); check();
  assert.throws(() => sortFiles([]), /one of each/); check();
}

// --- refused before anything is sent: no USB connection is even opened
{
  const damaged = fpga.slice(); damaged[5000] ^= 0x80;
  for (const [files, why] of [
    [[damaged], /damaged/], [[firmware(1), damaged], /damaged/], [[firmware(1), packed(4000, 2)], /map 1.*map 2/],
    [[firmware(null), fpga], /takes no FPGA image/],
  ] as [Uint8Array[], RegExp][]) {
    const s = new FakeScope();
    await assert.rejects(sendAll(files, s.opener, quiet), why); check();
    assert.equal(s.opens, 0); check();
  }
}

// --- the image alone: stored whole, the scope's own install followed to its end, through 0.21.1's restart with it
{
  const s = new FakeScope(), { out, r } = reporter();
  const res = await sendAll([fpga], s.opener, r);
  assert.deepEqual(s.stored?.data, fpgaImg); check();
  assert.equal(res.idn, null); check();
  assert.equal(res.image?.done, true); check();
  assert.match(res.image!.text, /restarted and runs the new FPGA image/); check();
  assert.equal(s.installs, 1); check();
  assert.equal(s.restarts, 1); check();
  assert.equal(s.opens, 2); check(); // the same scope opened again after its restart
  assert.equal(s.askedAfterDone, 0); check();
  assert.deepEqual(out.last, [100, 100]); check();
  assert.ok(out.stages.some((t) => /installs the FPGA image: leave it on/.test(t))); check();
  assert.ok(!s.lines.includes(':SYSTem:LOADer')); check();
  assert.deepEqual(gateLines(s).filter((l) => !ALLOWED.test(l)), []); check();
  assert.deepEqual(s.lines.filter((l) => /^:DEB/i.test(l) && !/^:DEBug:FPGA\? [67]$/.test(l)), []); check(); // reads of BUILD only
  assert.ok(s.lines.every((l) => l.length <= 256), 'every line fits SCPI_LINE_MAX'); check();
  // the same image again, running now: nothing sent
  const begun = s.lines.length;
  const again = await sendAll([fpga], s.opener, quiet);
  assert.match(again.image!.text, /runs this image already/); check();
  assert.equal(s.installs, 1); check();
  assert.ok(!s.lines.slice(begun).some((l) => l.startsWith(':SYST:GATE:STOR:BEG'))); check();
}

// --- 0.21.1's restart a command later (INST? said done first); 0.21.0, which answers on and loads after 10 s alone;
// and a scope that never comes back
{
  const late = new FakeScope();
  late.dropAt = 'done';
  const l = await sendAll([fpga], late.opener, quiet);
  assert.deepEqual([l.image?.done, late.restarts], [true, 1]); check();
  assert.match(l.image!.text, /restarted and runs/); check();

  const old = new FakeScope(), { out, r } = reporter();
  old.gen = '0.21.0';
  const o = await sendAll([fpga], old.opener, r);
  assert.equal(o.image?.done, true); check();
  assert.match(o.image!.text, /left alone for 10 s/); check();
  assert.equal(old.askedAfterDone, 0); check(); // a command now would hold up its reload
  assert.equal(old.opens, 1); check();
  assert.deepEqual(out.last, [100, 100]); check();
  // installed while nobody watched, waiting for its quiet moment: nothing sent, said as installed
  const begun = old.lines.length;
  assert.match((await sendAll([fpga], old.opener, quiet)).image!.text, /left alone for 10 s/); check();
  assert.ok(!old.lines.slice(begun).some((x) => x.startsWith(':SYST:GATE:STOR:BEG'))); check();

  const gone = new FakeScope();
  gone.backMs = Infinity;
  timing.back = 600;
  const t0 = Date.now();
  const g = await sendAll([fpga], gone.opener, quiet);
  assert.equal(g.image?.done, false); check();
  assert.match(g.image!.text, /did not come back with the new FPGA image within 1 s/); check();
  assert.ok(Date.now() - t0 < 5000); check();
  timing.back = 5000;
}

// --- the image already stored but not installed (a run after Stop watching or a lost link): its install is followed
{
  const pending = new FakeScope();
  preload(pending, fpga);
  const res = await sendAll([fpga], pending.opener, quiet);
  assert.equal(res.image?.done, true); check();
  assert.equal(pending.installs, 1); check();
  assert.ok(!pending.lines.some((l) => l.startsWith(':SYST:GATE:STOR:BEG'))); check();

  const refused = new FakeScope(); // stored, tried 3 times: the scope won't by itself
  preload(refused, fpga);
  refused.auto.text = 'Not installed: System menu';
  refused.look();
  const r2 = await sendAll([fpga], refused.opener, quiet);
  assert.equal(r2.image?.done, false); check();
  assert.match(r2.image!.text, /Not installed: System menu/); check();

  const held = new FakeScope(); // stored, then Restore Stock: sent anyway, the same CRC doesn't end that choice
  preload(held, fpga);
  held.auto = { held: true, text: '' };
  held.look();
  const r3 = await sendAll([fpga], held.opener, quiet, true);
  assert.equal(r3.image?.done, false); check();
  assert.match(r3.image!.text, /earlier choice/); check();
}

// --- Restore Stock on the scope (AUTO? 0): the firmware goes, the image doesn't, unless sent anyway
{
  const s = new FakeScope(), app = firmware(1, 8192);
  s.auto = { held: true, text: '' };
  s.running = 'stock';
  const res = await sendAll([app, fpga], s.opener, quiet);
  assert.deepEqual(s.flash, app); check();
  assert.deepEqual([res.idn, res.image?.done, res.image?.held], [MAIN_IDN, false, true]); check();
  assert.equal(res.image!.text, "Owon's FPGA design was chosen on the scope (Restore Stock): our image isn't sent."); check();
  assert.deepEqual(gateLines(s), [':SYST:GATE:AUTO?']); check(); // nothing stored: the choice stands
  assert.equal(s.auto.held, true); check();
  // Install our FPGA image anyway: stored, which ends the choice (another CRC), and installed
  const any = await sendAll([fpga], s.opener, quiet, true);
  assert.deepEqual(s.stored?.data, fpgaImg); check();
  assert.deepEqual([s.auto.held, s.installs, any.image?.done, any.image?.held], [false, 1, true, undefined]); check();
  assert.match(any.image!.text, /Switch the scope off and on/); check(); // stock's gateware ran: no reload
  const unread = new FakeScope(); // a choice it can't read holds it back the same way, and says so
  unread.auto = { held: true, text: 'Choice unreadable: System menu' };
  const u = await sendAll([fpga], unread.opener, quiet);
  assert.match(u.image!.text, /Restore Stock; Choice unreadable: System menu\): our image isn't sent/); check();
  assert.equal(unread.stored, null); check();
}

// --- the FPGA runs this image already: gwauto.c says nothing, and the flasher tells it by the BUILD registers
{
  const s = new FakeScope();
  preload(s, fpga);
  s.build = fpgaPackage(fpga).build;
  s.look();
  timing.start = 2000; // what a missed detection would wait before "has not started"
  const t0 = Date.now();
  const res = await sendAll([fpga], s.opener, quiet);
  assert.equal(res.image?.done, true); check();
  assert.match(res.image!.text, /runs this image already/); check();
  assert.ok(Date.now() - t0 < 1000); check();
  assert.equal(s.installs, 0); check();
  const stock = new FakeScope(); // stock's gateware: its registers say nothing about ours
  stock.running = 'stock';
  stock.build = fpgaPackage(fpga).build;
  const first = await sendAll([fpga], stock.opener, quiet);
  assert.equal(stock.installs, 1); check();
  assert.match(first.image!.text, /Switch the scope off and on/); check(); // stock's gateware can't load another image
}

// --- INST? still holds an earlier install's result: only an install seen busy counts
{
  const s = new FakeScope();
  await sendAll([fpga], s.opener, quiet);
  const res = await sendAll([packed(9000, 1, 0x2222)], s.opener, quiet);
  assert.equal(s.installs, 2); check();
  assert.equal(res.image?.done, true); check();
  assert.equal(s.askedAfterDone, 0); check();
}

// --- not FreeHDS's main image (any OpenOSC identity): refused before any FPGA command
{
  const ours = MAIN_IDN;
  MAIN_IDN = 'OpenOSC,DS1052,0123456789ABCDEF01234567,0.23.7';
  const s = new FakeScope();
  await assert.rejects(sendAll([fpga], s.opener, quiet), /not a FreeHDS scope/); check();
  assert.deepEqual(gateLines(s), []); check();
  MAIN_IDN = ours;
}

// --- firmware and image: a failure before the image is sent comes after the firmware is reported running
{
  const s = new FakeScope(), { out, r } = reporter();
  let ran = '';
  s.takesFpga = false;
  await assert.rejects(sendAll([firmware(1), fpga], s.opener, { ...r, firmware: (idn) => { ran = idn; } }), /update it first/); check();
  assert.equal(ran, MAIN_IDN); check();
  assert.notEqual(out.stages.at(-1), 'Updating the firmware'); check();
  const b = new FakeScope(), rb = reporter();
  b.busyBefore = 2;
  await sendAll([firmware(1), fpga], b.opener, rb.r);
  assert.ok(rb.out.stages.some((t) => /finish installing an earlier FPGA image/.test(t))); check();
}

// --- firmware and image, picked image first: the firmware goes first, through the loader, then the image to it
{
  const s = new FakeScope(), app = firmware(1, 8192);
  const res = await sendAll([fpga, app], s.opener, quiet);
  assert.equal(res.idn, MAIN_IDN); check();
  assert.deepEqual(s.flash, app); check();
  assert.deepEqual(s.stored?.data, fpgaImg); check();
  const at = (re: RegExp) => s.lines.findIndex((l) => re.test(l));
  assert.ok(at(/^:SYSTem:LOADer$/) >= 0 && at(/^:LOADer:RUN$/) > at(/^:SYSTem:LOADer$/)); check();
  assert.ok(at(/^:SYST:GATE:STOR:BEG /) > at(/^:LOADer:RUN$/)); check();
  assert.equal(res.image?.done, true); check();
}

// --- a transfer cut short: no image is kept, and the next run stores it whole
{
  const s = new FakeScope();
  s.cutAt = 40;
  await assert.rejects(sendAll([fpga], s.opener, quiet), /USB link closed.*Run again/); check();
  assert.equal(storedOf(s), null); check(); // a function call: TS would narrow s.stored to null for good
  assert.equal(s.installs, 0); check();
  s.cut = false; s.cutAt = -1; s.puts = 0;
  const res = await sendAll([fpga], s.opener, quiet);
  assert.deepEqual(s.stored?.data, fpgaImg); check();
  assert.equal(res.image?.done, true); check();
}

// --- a damaged line and a lost reply: each sent again from where the scope stands
{
  const s = new FakeScope();
  s.damageAt = 3; s.loseAt = 7;
  await sendAll([fpga], s.opener, quiet);
  assert.deepEqual(s.stored?.data, fpgaImg); check();
  const puts = s.lines.filter((l) => l.startsWith(':SYST:GATE:STOR:PUT? '));
  assert.equal(puts.filter((l) => l.startsWith(':SYST:GATE:STOR:PUT? 480,')).length, 2); check(); // the damaged one
  assert.ok(s.lines.includes(':SYST:GATE:STOR:PUT?')); check(); // asked where it stands after no reply
}

// --- the scope's side refuses or ends otherwise
{
  const loader = new FakeScope();
  loader.side = 'loader';
  await assert.rejects(sendAll([fpga], loader.opener, quiet), /the loader runs/); check();

  const old = new FakeScope();
  old.takesFpga = false;
  await assert.rejects(sendAll([fpga], old.opener, quiet), /takes no FPGA image: update it first/); check();

  const other = new FakeScope(); // its firmware drives another map: stored, never installed, and said so
  other.mapVersion = 2;
  const o = await sendAll([fpga], other.opener, quiet);
  assert.equal(o.image?.done, false); check();
  assert.match(o.image!.text, /Image needs other firmware/); check();
  assert.equal(other.installs, 0); check();

  const failing = new FakeScope();
  failing.failWith = 'Proof failed';
  const f = await sendAll([fpga], failing.opener, quiet);
  assert.equal(f.image?.done, false); check();
  assert.match(f.image!.text, /did not finish: Proof failed/); check();
  assert.doesNotMatch(f.image!.text, /run this again/); check();
  const bad = new FakeScope(); // gwinstall.c forgets an image whose stored copy is bad: it must be sent again
  bad.failWith = 'Stored image bad: send again';
  const b = await sendAll([fpga], bad.opener, quiet);
  assert.match(b.image!.text, /run this again to send it/); check();
  assert.doesNotMatch(b.image!.text, /next start/); check();

  const held = new FakeScope(); // a choice it can't read holds the automatic install back, even sent anyway
  held.auto = { held: true, text: 'Choice unreadable: System menu' };
  const h = await sendAll([fpga], held.opener, quiet, true);
  assert.match(h.image!.text, /earlier choice.*Choice unreadable/); check();
  assert.equal(held.installs, 0); check();

  const busy = new FakeScope(); // an earlier install still runs: waited for before anything is begun
  busy.busyBefore = 3;
  await sendAll([fpga], busy.opener, quiet);
  assert.equal(busy.busyBefore, 0); check();
  assert.deepEqual(busy.stored?.data, fpgaImg); check();

  const watched = new FakeScope(); // the dialog closed while it installs: the flasher stops asking
  const w = await sendAll([fpga], watched.opener, { ...quiet, stopped: () => true });
  assert.match(w.image!.text, /Stopped watching/); check();
  assert.deepEqual(watched.stored?.data, fpgaImg); check();
}

// ===== The release that comes with the page (src/fw/release.ts) =====
const hexOf = async (d: Uint8Array) => Buffer.from(await crypto.subtle.digest('SHA-256', d as Uint8Array<ArrayBuffer>)).toString('hex');
// release/ as the Pages build writes it: the files and their release.json; SERVE overrides what is served
async function site(version: string, files: Record<string, Uint8Array>, serve: Record<string, Uint8Array> = {}) {
  const entries = await Promise.all(Object.entries(files).map(async ([name, d]) => ({ name, size: d.length, sha256: await hexOf(d) })));
  const json = { tag: `v${version}`, version, files: entries };
  const got: string[] = [];
  const fetchFn: Fetch = async (url) => {
    got.push(url);
    const name = url.replace(/^\.\/release\//, '');
    if (name === 'release.json') return Response.json(json);
    const d = serve[name] ?? files[name];
    return d ? new Response(d as Uint8Array<ArrayBuffer>) : new Response('', { status: 404 });
  };
  return { json, fetchFn, got };
}
const relApp = firmware(1, 6000);

// --- release.json: read as the workflow writes it; anything malformed refused
{
  const { json, fetchFn } = await site('0.21.0', { 'app.bin': relApp, 'freehds-fpga-0.21.0.fpga': fpga, 'install.bin': install });
  const rel = (await fetchRelease(RELEASE_DIR, fetchFn))!;
  assert.deepEqual([rel.tag, rel.version, rel.files.length], ['v0.21.0', '0.21.0', 3]); check();
  assert.equal(releaseEntry(rel, 'fpga')?.name, 'freehds-fpga-0.21.0.fpga'); check();
  assert.equal(releaseEntry(rel, 'install.bin')?.size, install.length); check();
  const f0 = json.files[0];
  for (const [bad, why] of [
    [null, /not an object/], [{ ...json, tag: 'v0.20.0' }, /tag and version/], [{ ...json, files: 'x' }, /no file list/],
    [{ ...json, files: [{ ...f0, name: '../app.bin' }] }, /a file name/], [{ ...json, files: [{ ...f0, size: 1.5 }] }, /size/],
    [{ ...json, files: [{ ...f0, sha256: 'AB' }] }, /SHA-256/],
    [{ ...json, files: [{ ...f0, name: 'freehds-fpga-a.fpga' }, { ...f0, name: 'freehds-fpga-b.fpga' }] }, /more than one FPGA/],
  ] as [unknown, RegExp][]) { assert.throws(() => parseRelease(bad), why); check(); }
  assert.equal(await fetchRelease(RELEASE_DIR, async () => new Response('', { status: 404 })), null); check(); // a page without one
}

// --- a file that isn't release.json's: refused before any connection
{
  const tampered = relApp.slice(); tampered[3000] ^= 1;
  const a = await site('0.21.0', { 'app.bin': relApp, 'freehds-fpga-0.21.0.fpga': fpga }, { 'app.bin': tampered });
  await assert.rejects(releaseUpdateFiles((await fetchRelease(RELEASE_DIR, a.fetchFn))!, RELEASE_DIR, a.fetchFn), /app\.bin: its SHA-256 differs/); check();
  const b = await site('0.21.0', { 'app.bin': relApp, 'freehds-fpga-0.21.0.fpga': fpga }, { 'freehds-fpga-0.21.0.fpga': fpga.subarray(0, 1000) });
  await assert.rejects(releaseUpdateFiles((await fetchRelease(RELEASE_DIR, b.fetchFn))!, RELEASE_DIR, b.fetchFn), /1000 bytes, the release says/); check();
  const c = await site('0.21.0', { 'app.bin': relApp, 'freehds-fpga-0.21.0.fpga': packed(500, 2) }); // the pair apart
  await assert.rejects(releaseUpdateFiles((await fetchRelease(RELEASE_DIR, c.fetchFn))!, RELEASE_DIR, c.fetchFn), /map 1.*map 2/); check();
  const d = await site('0.21.0', { 'install.bin': install });
  await assert.rejects(releaseUpdateFiles((await fetchRelease(RELEASE_DIR, d.fetchFn))!, RELEASE_DIR, d.fetchFn), /no app\.bin/); check();
}

// --- the whole release to an older scope: both files, firmware first; again: up to date, nothing sent
{
  const { fetchFn, got } = await site('0.21.0', { 'app.bin': relApp, 'freehds-fpga-0.21.0.fpga': fpga });
  const rel = (await fetchRelease(RELEASE_DIR, fetchFn))!;
  const files = await releaseUpdateFiles(rel, RELEASE_DIR, fetchFn);
  assert.ok(got.every((u) => u.startsWith('./release/'))); check(); // the page's own folder: no other origin
  const s = new FakeScope();
  const plan = await planUpdate(files, rel.version, s.opener);
  assert.equal(plan.running, '0.19.0'); check();
  assert.deepEqual(plan.send, [relApp, fpga]); check();
  await sendAll(plan.send, s.opener, quiet);
  assert.deepEqual([s.flash, s.stored?.data], [relApp, fpgaImg]); check();
  const ours = MAIN_IDN;
  MAIN_IDN = MAIN_IDN.replace(/[^,]*$/, '0.21.0'); // the fake's main image starts as the new version
  s.build = fpgaPackage(fpga).build; // and the FPGA loads the new image
  const before = s.lines.length;
  const again = await planUpdate(files, rel.version, s.opener);
  assert.deepEqual([again.running, again.fpgaRuns, again.send.length], ['0.21.0', true, 0]); check();
  assert.deepEqual(s.lines.slice(before).filter((l) => !/^(\*IDN\?|:SYST:GATE:INFO\?|:DEBug:FPGA\? [67])$/.test(l)), []); check(); // questions only
  // the firmware the release's, its FPGA image not running yet: only the image goes
  s.build = 0x0badc0de;
  assert.deepEqual((await planUpdate(files, rel.version, s.opener)).send, [fpga]); check();
  // a bench build of the same version is not the release's firmware
  MAIN_IDN = MAIN_IDN.replace(/[^,]*$/, '0.21.0+bench-e6');
  assert.deepEqual((await planUpdate(files, rel.version, s.opener)).send, [relApp, fpga]); check();
  MAIN_IDN = ours;
}

// --- a release without an FPGA image: the firmware alone; a scope in its loader gets it whatever it ran
{
  const { fetchFn } = await site('0.21.0', { 'app.bin': relApp, 'install.bin': install });
  const rel = (await fetchRelease(RELEASE_DIR, fetchFn))!;
  const files = await releaseUpdateFiles(rel, RELEASE_DIR, fetchFn);
  assert.equal(files.fpga, undefined); check();
  const s = new FakeScope();
  const plan = await planUpdate(files, rel.version, s.opener);
  assert.deepEqual(plan.send, [relApp]); check();
  const res = await sendAll(plan.send, s.opener, quiet);
  assert.deepEqual([res.idn, res.image], [MAIN_IDN, null]); check();
  assert.deepEqual(gateLines(s).filter((l) => !/^:SYST:GATE:INFO\?$/.test(l)), []); check(); // nothing of the FPGA's but a question
  const l = new FakeScope();
  l.side = 'loader';
  assert.deepEqual((await planUpdate(files, rel.version, l.opener)).send, [relApp]); check();
  const ours = MAIN_IDN;
  MAIN_IDN = 'OpenOSC,DS1052,0123456789ABCDEF01234567,0.21.0';
  await assert.rejects(planUpdate(files, rel.version, new FakeScope().opener), /not a FreeHDS scope/); check();
  MAIN_IDN = ours;
}

passed('fwupdate');
