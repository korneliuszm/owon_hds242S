// FreeHDS main-image update through the resident loader over USB: tools/oscupdate.py's USB path (FreeHDS
// docs/loader-and-updates.md, docs/web-flasher.md). The pipe is injected: WebUSB in the browser, a fake in the checks.

// Repeated from FreeHDS src/layout.h (tools/check_layout.py compares them)
export const FLASH_PAGE = 0x800;
// Two boards take the same app.bin (docs/models.md): a 512 KB MCU the whole file, the newer HDS242S with 1 MB, whose
// loader says APP_BASE_1M, without its first LEAD_SIZE bytes, the lead page (src/lead.c)
export const APP_BASE_512K = 0x0800d000;
export const APP_MAX_512K = 0x5f800;
export const APP_BASE_1M = 0x0800d800;
export const APP_MAX_1M = 0x5f000;
export const LAYOUT_NUMBER = 3;
export const LEAD_SIZE = 0x800;
export const LEAD_TAG_OFF = 0x10;
export const LEAD_TAG_MAGIC = 0x4f534c50;
export const LEAD_VERSION = 1;
export const APP_LINK_BASE = 0x0800d800;
export const APP_TAG_OFF = 0x100;
export const APP_TAG_MAGIC = 0x4f534154;
export const STAGE0_TAG_OFF = 0x7f0;
export const STAGE0_TAG_MAGIC = 0x4f535330;
const CHUNK = 112; // bytes per :LOADer:DATA line: header + 224 hex digits within the loader's 256 characters
const CHECK_EVERY = 64; // lines between :SYSTem:ERRor? checks
const RUN_WAIT_MS = 15000;

// One open connection to the scope's vendor interface: lines out, lines (replies) in.
export type Pipe = {
  write(line: string): Promise<void>;
  line(timeoutMs: number): Promise<string>; // the next reply line; rejects after timeoutMs with no line
  drain(): void; // drops replies not yet read
  close(): Promise<void>;
};
// Opens the scope once it answers, waiting up to waitMs (it re-enumerates at every hand-off).
export type Opener = (waitMs: number) => Promise<Pipe>;
export type Report = {
  log(text: string): void;
  progress(done: number, total: number): void;
  stage?(what: string): void; // what the progress bar now counts (fpga.ts)
  stopped?(): boolean; // true: stop watching the scope's own install (fpga.ts), which goes on by itself
  firmware?(idn: string): void; // the new firmware runs, before the FPGA image goes (fpga.ts)
};

export class UpdateError extends Error {}

export const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));

const TABLE = (() => {
  const t = new Uint32Array(256);
  for (let n = 0; n < 256; n++) {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    t[n] = c >>> 0;
  }
  return t;
})();

// CRC-32 as zlib's, which the loader checks
export function crc32(data: Uint8Array): number {
  let c = 0xffffffff;
  for (let i = 0; i < data.length; i++) c = TABLE[(c ^ data[i]) & 0xff] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

export const hex8 = (n: number) => n.toString(16).toUpperCase().padStart(8, '0');
const u32 = (b: Uint8Array, o: number) => (b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24)) >>> 0;

export type Layout = { number: number; base: number; max: number; dry: boolean };

// :LOADer:LAYout?: <base hex>,<max bytes>,<layout number>,<1 in a rehearsal>
export function parseLayout(reply: string): Layout {
  const p = reply.trim().split(',');
  const [base, max, number] = [parseInt(p[0], 16), parseInt(p[1], 10), parseInt(p[2], 10)];
  if (p.length < 3 || [base, max, number].some(Number.isNaN)) throw new UpdateError(`not a layout: ${reply}`);
  return { number, base, max, dry: p[3] === '1' };
}

export function vectorsOk(img: Uint8Array, base = APP_BASE_512K): boolean {
  if (img.length < 8) return false;
  const sp = u32(img, 0), reset = u32(img, 4);
  return sp > 0x20000000 && sp <= 0x2000fff0 && (reset & 1) === 1 && reset - 1 >= base && reset - 1 < base + img.length;
}

// IMG has OFF's words; past its end nothing matches, as in erased flash
const has = (img: Uint8Array, off: number, words: number[]) =>
  img.length >= off + 4 * words.length && words.every((w, i) => u32(img, off + 4 * i) === w);

// An app.bin for both boards: our lead page, then an image with its own tag, both for APP_LINK_BASE
export const hasLeadPage = (img: Uint8Array) =>
  has(img, LEAD_TAG_OFF, [LEAD_TAG_MAGIC, LEAD_VERSION, APP_LINK_BASE]) && has(img, LEAD_SIZE + APP_TAG_OFF, [APP_TAG_MAGIC, APP_LINK_BASE]);

const at = (l: Layout, base: number, max: number) => l.number === LAYOUT_NUMBER && l.base === base && l.max === max;
const is1M = (l: Layout) => at(l, APP_BASE_1M, APP_MAX_1M);

// What the loader gets of the file IMG: all of it, on the 1 MB board without the lead page
export const toSend = (img: Uint8Array, layout: Layout) => (is1M(layout) ? img.subarray(LEAD_SIZE) : img);

// Why the file IMG does not go to a loader of LAYOUT (null if it does)
export function checkImage(img: Uint8Array, layout: Layout): string | null {
  if (layout.dry) return 'the loader is in a rehearsal: it writes nothing; power-cycle the scope';
  if (layout.number === 2)
    return 'the loader serves layout V2 (48 KB loader slots): move the unit to layout V3 first with the migration image M3 and tools/oscupdate.py --migrate from tag layout-v2-migration (FreeHDS docs/install-recovery.md section 8)';
  if (!is1M(layout) && !at(layout, APP_BASE_512K, APP_MAX_512K))
    return `the loader serves layout V${layout.number} at 0x${layout.base.toString(16)} (${layout.max} bytes), which this flasher does not know (FreeHDS docs/models.md)`;
  if (has(img, STAGE0_TAG_OFF, [STAGE0_TAG_MAGIC])) return 'a stage 0 or an install image, for a probe: pick app.bin, not install.bin';
  if (is1M(layout) && !hasLeadPage(img))
    return 'this scope is the newer HDS242S with a 1 MB MCU, and the file is not an app.bin for it: those up to 0.24 are for the 512 KB boards alone';
  const sent = toSend(img, layout);
  if (sent.length < 8 || sent.length > layout.max) return `${sent.length} bytes; the loader takes 8 to ${layout.max}`;
  if (!vectorsOk(sent, layout.base)) return `not a main image linked at 0x${layout.base.toString(16)}: pick app.bin, not install.bin`;
  if (has(sent, APP_TAG_OFF, [APP_TAG_MAGIC]) && !has(sent, APP_TAG_OFF, [APP_TAG_MAGIC, layout.base]))
    return `an app.bin without its first ${LEAD_SIZE} bytes: pick the whole file`;
  return null;
}

const hex = (b: Uint8Array) => Array.from(b, (x) => x.toString(16).padStart(2, '0')).join('');
export const dataLine = (img: Uint8Array, off: number) => `:LOADer:DATA ${off},${hex(img.subarray(off, off + CHUNK))}`;
export const isLoader = (idn: string) => idn.includes('loader');
// FreeHDS's main image, under its name or an older one; never an OpenOSC identity
export const isFreeHds = (idn: string) => /^(FreeHDS|OpenHDS|OpenScopemeter),/.test(idn);

export async function query(p: Pipe, cmd: string, timeoutMs = 2000) {
  p.drain();
  await p.write(cmd);
  return (await p.line(timeoutMs)).trim();
}

async function check(p: Pipe, what: string) {
  const err = await query(p, ':SYSTem:ERRor?');
  if (!err.startsWith('0')) throw new UpdateError(`${what}: ${err} ${await query(p, ':LOADer:STATus?').catch(() => '')}`);
}

export async function clearErrors(p: Pipe) {
  for (let i = 0; i < 16; i++) if ((await query(p, ':SYSTem:ERRor?')).startsWith('0')) break; // left by a cut-short run
}

async function loaderLayout(p: Pipe): Promise<Layout> {
  for (let i = 0; i < 2; i++) {
    try { return parseLayout(await query(p, ':LOADer:LAYout?')); } catch { /* asked twice */ }
  }
  throw new UpdateError('the loader does not answer :LOADer:LAYout? (layout V1, no longer supported): install by SWD');
}

async function intoLoader(open: Opener, r: Report): Promise<Pipe> {
  let p = await open(10000);
  const idn = await query(p, '*IDN?');
  if (isLoader(idn)) return p;
  if (!isFreeHds(idn)) {
    await p.close();
    throw new UpdateError(`not a FreeHDS scope: ${idn}`);
  }
  r.log(`main image: ${idn}; into the loader`);
  await p.write(':SYSTem:LOADer'); // no reply: the scope hands over and re-enumerates
  await p.close();
  await sleep(1000);
  p = await open(10000);
  const now = await query(p, '*IDN?');
  if (!isLoader(now)) {
    await p.close();
    throw new UpdateError(`still the main image after :SYSTem:LOADer: ${now}`);
  }
  return p;
}

// The identity after :LOADer:RUN, once it is not the loader's
async function waitRunning(open: Opener): Promise<string> {
  let last = 'no answer';
  for (const end = Date.now() + RUN_WAIT_MS; ;) {
    try {
      const p = await open(2000);
      try { last = await query(p, '*IDN?'); } finally { await p.close(); }
      if (!isLoader(last)) return last;
    } catch (e) {
      last = `no answer (${(e as Error).message})`;
    }
    if (Date.now() >= end) throw new UpdateError(`the image did not start after :LOADer:RUN: ${last}. The loader is still in charge: run the update again`);
    await sleep(500);
  }
}

// The whole update; resolves with the running image's *IDN?. A failure leaves the loader in charge: run it again.
export async function update(file: Uint8Array, open: Opener, r: Report): Promise<string> {
  let p: Pipe | null = await intoLoader(open, r);
  try {
    r.log(`loader: ${await query(p, '*IDN?')}`);
    const layout = await loaderLayout(p);
    await clearErrors(p);
    const refusal = checkImage(file, layout);
    if (refusal) throw new UpdateError(refusal);
    const img = toSend(file, layout);
    const t0 = Date.now();
    await p.write(`:LOADer:BEGin ${img.length},${hex8(crc32(img))}`);
    await check(p, 'begin');
    // Paced by USB flow control; the loader's flash writes set the rate (10 s for 258 KB, as oscupdate.py)
    for (let off = 0, n = 0; off < img.length; off += CHUNK, n++) {
      await p.write(dataLine(img, off));
      if (n % CHECK_EVERY === CHECK_EVERY - 1) {
        await check(p, `data at ${off}`);
        r.progress(off + CHUNK, img.length);
      }
    }
    r.progress(img.length, img.length);
    const end = await query(p, ':LOADer:END?', 10000);
    const s = (Date.now() - t0) / 1000;
    r.log(`${img.length} bytes in ${s.toFixed(1)} s: ${end}`);
    if (end !== 'OK') {
      await check(p, 'end');
      throw new UpdateError(`end: ${end}`);
    }
    await p.write(':LOADer:RUN'); // no reply: the loader detaches and jumps
    await p.close();
    p = null;
    await sleep(1000);
    const idn = await waitRunning(open);
    r.log(`running: ${idn}`);
    return idn;
  } finally {
    await p?.close();
  }
}
