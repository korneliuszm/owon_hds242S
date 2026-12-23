// FreeHDS's FPGA image to the scope's running main image over USB: tools/oscupdate.py's store_fpga (FreeHDS
// docs/gateware.md "By itself", docs/web-flasher.md). The scope keeps it in its data flash and installs it by itself
// (src/gwstore.c, gwauto.c); nothing here writes the FPGA's flash or sends Restore, KEEP or BEGin.
import {
  clearErrors, crc32, hex8, isFreeHds, isLoader, query, sleep, update, UpdateError, type Opener, type Pipe, type Report,
} from './update';

// src/gwstore.h: "OSGW", format, image length, CRC, BUILD, VERSION, zeros, CRC-32 of the first 60 (little endian)
const MAGIC = [0x4f, 0x53, 0x47, 0x57];
const FORMAT = 1;
const HEAD = 64;
const PUT = ':SYST:GATE:STOR:PUT';
const LINE = 160; // image bytes a PUT? line, as oscupdate.py over USB (GWS_PUT_MAX is 192)
const TRIES = 8; // replies in a row without progress before giving up
// The waits, in ms; the checks shorten them
export const timing = {
  reply: 3000, // a PUT? line answered
  settle: 3000, // gwauto.h GWA_STORE_MS: the scope looks at a new image this long after the transfer
  poll: 1500, // between two looks at its install
  busy: 1000, // between two looks at an earlier install
  erase: 200, // between two looks at its data flash
  start: 90_000, // for its install to begin while it names nothing it waits for
  back: 30_000, // for the scope to come back on USB after its restart with the new image
};
const INSTALL_MS = 600_000; // the scope's own install, waited for
const ERASE_MS = 180_000; // 157 sectors, 800 ms each at worst, 45 ms typical
// What the scope's AUTO? names while it waits (gateware.c blocked(), gwauto.c wait_step): anything else ends the wait
const PASSING = ['Waits for a quiet moment', 'Switch the generator off first', 'Battery low: connect USB'];
const FINISH = 'Switch off and on to finish'; // gwauto.c finish_text: in the FPGA's flash, loaded at the next power-on
const RELOAD = ['Loads once nothing is saving', 'Loads when the scope is idle']; // gwauto.c run_step: installed, about to load (0.21.0's text second)

export type FpgaPackage = { img: Uint8Array; build: number; version: number };

const u32 = (b: Uint8Array, o: number) => (b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24)) >>> 0;
export const isFpgaFile = (d: Uint8Array) => d.length >= 4 && MAGIC.every((m, i) => d[i] === m);

// The image, BUILD and VERSION (register map) of a file made by tools/gateware.py pack
export function fpgaPackage(data: Uint8Array): FpgaPackage {
  const img = data.subarray(HEAD);
  if (data.length <= HEAD || !isFpgaFile(data) || u32(data, 4) !== FORMAT || u32(data, 60) !== crc32(data.subarray(0, 60)) ||
      u32(data, 8) !== img.length || u32(data, 12) !== crc32(img))
    throw new UpdateError('a damaged FPGA image file: download or pack it again');
  return { img, build: u32(data, 16), version: u32(data, 20) };
}

// The FPGA register map a main image drives (src/gwinstall.h GWI_MAP_TEXT); null: it takes no FPGA image
export function firmwareMap(app: Uint8Array): number | null {
  const m = /FPGA-MAP:(\d+)\0/.exec(new TextDecoder('latin1').decode(app));
  return m ? Number(m[1]) : null;
}

export type Files = { app?: Uint8Array; fpga?: Uint8Array };

// One firmware, one FPGA image, or one of each, sorted; refused unless they belong together (oscupdate.py sort_files)
export function sortFiles(files: Uint8Array[]): Files {
  const fpga = files.filter(isFpgaFile), app = files.filter((f) => !isFpgaFile(f));
  if (!files.length || fpga.length > 1 || app.length > 1)
    throw new UpdateError('give one firmware (app.bin), one FPGA image (fpga.bin), or one of each');
  if (fpga.length) {
    const { version } = fpgaPackage(fpga[0]);
    const drives = app.length ? firmwareMap(app[0]) : version;
    if (drives === null) throw new UpdateError('this firmware takes no FPGA image: nothing sent');
    if (drives !== version)
      throw new UpdateError(`the firmware drives FPGA map ${drives}, the FPGA image has map ${version}: nothing sent. Take both from the same release`);
  }
  return { app: app[0], fpga: fpga[0] };
}

// Python's str.split(sep, n): the last part keeps the rest
function splitN(s: string, n: number): string[] {
  const p = s.split(',');
  return [...p.slice(0, n), p.slice(n).join(',')];
}

const b64 = (b: Uint8Array) => btoa(Array.from(b, (x) => String.fromCharCode(x)).join('')).replace(/=+$/, '');
export const putLine = (img: Uint8Array, off: number, n: number) => {
  const part = img.subarray(off, off + n);
  return `${PUT}? ${off},${b64(part)},${hex8(crc32(part))}`;
};

// FreeHDS's main image on P, or refused
async function mainImage(p: Pipe) {
  const idn = await query(p, '*IDN?');
  if (isLoader(idn)) throw new UpdateError('the loader runs: the FPGA image goes to the main image, start that first (power off and on)');
  if (!isFreeHds(idn)) throw new UpdateError(`not a FreeHDS scope: ${idn}`);
}

// Sends the packed image to the main image on P; false: the scope holds it already
export async function storeFpga(data: Uint8Array, p: Pipe, r: Report): Promise<boolean> {
  const { img, build, version } = fpgaPackage(data);
  const crc = crc32(img);
  r.stage?.('Asking the scope about its FPGA image');
  await mainImage(p);
  const held = await query(p, ':SYST:GATE:STOR?').catch(() => 'error');
  if (held === 'error') throw new UpdateError('this firmware takes no FPGA image: update it first (app.bin)');
  if (held === `${img.length},${hex8(crc)},${hex8(build)},${version}`) {
    r.log(`FPGA image ${hex8(build)} is on the scope already`);
    return false;
  }
  for (const end = Date.now() + INSTALL_MS; (await query(p, ':SYST:GATE:INST?')).startsWith('busy');) {
    r.stage?.('Waiting for the scope to finish installing an earlier FPGA image: leave it on');
    if (Date.now() > end) throw new UpdateError('the scope is still installing its stored FPGA image');
    await sleep(timing.busy);
  }
  await clearErrors(p);

  const state = async () => splitN(await query(p, ':SYST:GATE:STOR:STAT?'), 4); // state,done,total,next,why
  const wait = async (until: string) => {
    let st: string[];
    for (const end = Date.now() + ERASE_MS; (st = await state())[0] === 'busy';) {
      if (Date.now() > end) throw new UpdateError('the scope is still busy with its data flash');
      r.progress(Number(st[1]) || 0, Number(st[2]) || 1);
      await sleep(timing.erase);
    }
    if (st[0] !== until) {
      const again = st[4].includes("stock's") ? '' : '. Run again'; // nothing was erased: the same next time
      throw new UpdateError(`FPGA image: ${st[0]}, ${st[4]}${again}`);
    }
  };
  const order = async (cmd: string) => {
    await p.write(cmd);
    const err = await query(p, ':SYST:ERR?');
    if (!err.startsWith('0'))
      throw new UpdateError(`the scope refused ${cmd.split(' ')[0]}: ${err} (an install running, or no usable data flash)`);
  };

  await order(`:SYST:GATE:STOR:BEG ${img.length},${hex8(crc)},${hex8(build)},${version}`);
  r.stage?.('Erasing its place in the data flash');
  await wait('receiving');
  r.stage?.('Sending the FPGA image');
  const t0 = Date.now();
  // One answered PUT? line at a time; a damaged or lost line is sent again from where the scope stands
  const ask = async (line: string): Promise<string | null> => {
    p.drain();
    await p.write(line); // a broken link throws here: the scope keeps nothing of a transfer cut short
    try { return (await p.line(timing.reply)).trim(); } catch { return null; }
  };
  try {
    for (let off = 0, stalls = 0; off < img.length;) {
      const reply = (await ask(putLine(img, off, Math.min(LINE, img.length - off)))) ?? (await ask(`${PUT}?`));
      if (reply !== null && !/^\d+$/.test(reply)) throw new UpdateError(`data at ${off}: ${reply}`);
      const got = reply === null ? off : Number(reply);
      if (got > img.length) throw new UpdateError(`data at ${off}: the scope counts ${got} of ${img.length} bytes`);
      stalls = got > off ? 0 : stalls + 1;
      if (stalls >= TRIES) throw new UpdateError(`data at ${off}: no progress after ${TRIES} tries`);
      off = got;
      r.progress(off, img.length);
    }
  } catch (e) {
    const st = await state().then((s) => s.join(','), () => 'no answer');
    throw new UpdateError(`${(e as Error).message}; ${st}. Run again`);
  }
  r.log(`${img.length} bytes in ${((Date.now() - t0) / 1000).toFixed(1)} s`);
  await order(':SYST:GATE:STOR:END');
  r.stage?.('The scope checks the image');
  await wait('done');
  r.log(`FPGA image ${hex8(build)} is on the scope`);
  return true;
}

// held: not sent, by the scope's lasting choice of Owon's design (sendAll's ANYWAY overrides it)
export type Installed = { done: boolean; text: string; held?: boolean };

// Does the FPGA run the image with BUILD? INFO?'s second field, then our gateware's BUILD registers 06 and 07 (read only;
// docs/gateware-registers.md). gwauto.c says nothing then, as for an image it hasn't looked at yet
export async function runs(p: Pipe, build: number): Promise<boolean> {
  if ((await query(p, ':SYST:GATE:INFO?').catch(() => '')).split(',')[1] !== 'freehds') return false;
  const [lo, hi] = [Number(await query(p, ':DEBug:FPGA? 6')), Number(await query(p, ':DEBug:FPGA? 7'))];
  return ((hi << 16 | lo) >>> 0) === build;
}

// AUTO?: 1|0 (0: the lasting choice holds it back), then what it waits for or ended with
async function autoState(p: Pipe) {
  const a = await query(p, ':SYST:GATE:AUTO?').catch(() => 'error');
  if (a === 'error') return { held: false, text: '' }; // a firmware without it: INST? alone
  const [on, text] = splitN(a, 1);
  return { held: on === '0', text: text === '-' ? '' : text };
}

const STOPPED = 'Stopped watching: the scope goes on by itself and says on its screen when it is done.';

// The open link, replaced when the scope comes back from a restart
export type Link = { p: Pipe };

// 0.21.1 restarts with the installed image at once (gwauto.c A_RELOAD), so the link drops: wait for the same scope to
// come back (its serial; WebUSB's grant survives) and tell the image by its BUILD registers
async function restarted(link: Link, open: Opener, r: Report, build: number): Promise<Installed> {
  r.stage?.('The scope restarts with the new FPGA image: leave it on');
  r.progress(100, 100);
  const end = Date.now() + timing.back;
  for (;;) {
    if (r.stopped?.()) return { done: false, text: STOPPED };
    try {
      await query(link.p, '*IDN?'); // throws on a dropped link; runs() alone would not
      if (await runs(link.p, build)) return { done: true, text: 'Installed: the scope restarted and runs the new FPGA image.' };
    } catch {
      await link.p.close().catch(() => {});
      const left = end - Date.now();
      if (left > 0) {
        try { link.p = await open(left); continue; } catch { /* not back */ }
      }
    }
    if (Date.now() >= end) break;
    await sleep(timing.poll);
  }
  return { done: false, text: `The scope did not come back with the new FPGA image within ${Math.round(timing.back / 1000)} s. Look at its screen; System > FPGA image shows what it runs.` };
}

// Follows the scope's own install of the stored image with BUILD, from :SYST:GATE:INST? (state,target,percent,message)
// and AUTO?. 0.21.1 then restarts with it (followed through the link's drop); 0.21.0 loads it after 10 s without a
// command, so the asking stops. INST? keeps the last install's result, maybe an older image's: only one seen busy counts
export async function followInstall(link: Link, open: Opener, r: Report, build: number): Promise<Installed> {
  const reloads = 'Installed. The scope loads it once it has been left alone for 10 s (FreeHDS 0.21.0; later versions at once): leave it on.';
  const t0 = Date.now();
  let started = 0, said = '';
  r.stage?.('Waiting for the scope to start its install');
  r.progress(0, 100);
  await sleep(timing.settle);
  for (;;) {
    if (r.stopped?.()) return { done: false, text: STOPPED };
    let reply: string;
    try {
      reply = await query(link.p, ':SYST:GATE:INST?');
    } catch (e) {
      if (started) return restarted(link, open, r, build); // the restart at the install's end
      throw e;
    }
    const st = splitN(reply, 3);
    if (st[0] === 'busy') {
      if (!started) {
        started = Date.now();
        r.stage?.('The scope installs the FPGA image: leave it on');
        r.log('installing: the scope keeps stock\'s image as a fallback, the first time also tests putting it back, then writes ours and checks it');
      }
      r.progress(Number(st[2]) || 0, 100);
      if (Date.now() - started > INSTALL_MS) return { done: false, text: `The install still runs after ${INSTALL_MS / 60000} minutes: leave the scope on; it says on its screen when it is done.` };
    } else if (started) {
      if (st[0] === 'done' && st[1] === 'freehds') {
        r.progress(100, 100);
        const { text } = await autoState(link.p); // no answer: the restart has begun
        if (text === FINISH) return { done: true, text: 'Installed. Switch the scope off and on to finish.' };
        return text === RELOAD[1] ? { done: true, text: reloads } : restarted(link, open, r, build);
      }
      const next = /send again/i.test(st[3]) ? 'The scope dropped its stored copy: run this again to send it.' : 'System > FPGA image on the scope shows what it can do next.';
      return { done: false, text: `The install did not finish: ${st[3]}. ${next}` };
    } else {
      if (await runs(link.p, build)) {
        r.progress(100, 100);
        return { done: true, text: 'The FPGA runs this image already.' };
      }
      const a = await autoState(link.p);
      if (a.text === RELOAD[0]) return restarted(link, open, r, build); // installed while nobody watched, restarting
      if (a.text === RELOAD[1]) return { done: true, text: reloads };
      if (a.held)
        return { done: false, text: `The scope keeps the FPGA image it has, by an earlier choice (Restore Stock, or a computer wrote its FPGA flash)${a.text ? `: ${a.text}` : ''}. To install this one: System > FPGA image > Install FreeHDS.` };
      if (a.text === FINISH) return { done: true, text: 'The image is in the FPGA\'s flash already. Switch the scope off and on to finish.' };
      if (a.text && !PASSING.includes(a.text)) return { done: false, text: `The scope did not install it: ${a.text}.` };
      if (a.text && a.text !== said) r.log(`the scope waits: ${a.text}`);
      said = a.text;
      if (Date.now() - t0 > (a.text ? INSTALL_MS : timing.start))
        return { done: false, text: `The install has not started${a.text ? ` (${a.text})` : ''}. The scope installs the image by itself when it can and says so on its screen.` };
    }
    await sleep(timing.poll);
  }
}

export type Result = { idn: string | null; image: Installed | null };

// Firmware first (through the loader), then the FPGA image to the new main image, then its install followed. Both files
// are checked, and against each other, before anything is sent. A scope holding Owon's design by a lasting choice
// (Restore Stock) gets no image unless ANYWAY: storing one with another CRC would end that choice (gwauto.c)
export async function sendAll(picked: Uint8Array[], open: Opener, r: Report, anyway = false): Promise<Result> {
  const files = sortFiles(picked);
  const res: Result = { idn: null, image: null };
  if (files.app) {
    r.stage?.('Updating the firmware');
    res.idn = await update(files.app, open, r);
  }
  if (!files.fpga) return res;
  if (res.idn) r.firmware?.(res.idn);
  const link: Link = { p: await open(10000) };
  try {
    await mainImage(link.p);
    const a = await autoState(link.p);
    if (a.held && !anyway) {
      res.image = { done: false, held: true, text: `Owon's FPGA design was chosen on the scope (Restore Stock${a.text ? `; ${a.text}` : ''}): our image isn't sent.` };
      r.log(res.image.text);
      return res;
    }
    // Already stored (a run after Stop watching or a lost link): its install is followed all the same
    await storeFpga(files.fpga, link.p, r);
    res.image = await followInstall(link, open, r, fpgaPackage(files.fpga).build).catch((e: Error) => ({
      done: false, text: `No answer while it installs (${e.message}): the scope goes on by itself and says on its screen when it is done. Leave it on.`,
    }));
    r.log(res.image.text);
    return res;
  } finally {
    await link.p.close();
  }
}
