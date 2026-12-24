// The latest FreeHDS release's files, which the Pages build puts beside the page (release/, written by
// scripts/release-files.mts; docs/web-flasher.md): release.json gives each file's size and SHA-256, checked before
// any connection. Then what the scope needs of them, from its *IDN? and the build its FPGA runs.
import { fpgaPackage, runs, sortFiles, type Files } from './fpga';
import { isFreeHds, isLoader, query, UpdateError, type Opener } from './update';

export type ReleaseFile = { name: string; size: number; sha256: string };
export type Release = { tag: string; version: string; files: ReleaseFile[] };
export type Fetch = (url: string, init?: RequestInit) => Promise<Response>;

export const RELEASE_DIR = './release/';
export const FPGA_NAME = /^freehds-fpga-[\w.+-]+\.fpga$/; // tools/gateware.py pack, as docs/releasing.md names it
const NAME = /^[\w.+-]+$/; // a file beside release.json, never a path

// release.json, refused unless every field is there and well formed
export function parseRelease(json: unknown): Release {
  const bad = (why: string): never => { throw new UpdateError(`release.json: ${why}`); };
  const o = json as Partial<Release> | null;
  if (typeof o !== 'object' || o === null) bad('not an object');
  if (typeof o!.tag !== 'string' || typeof o!.version !== 'string' || !o!.version || o!.tag !== `v${o!.version}`)
    bad('tag and version missing or apart');
  if (!Array.isArray(o!.files)) bad('no file list');
  const files = o!.files!.map((f: Partial<ReleaseFile>) => {
    if (typeof f?.name !== 'string' || !NAME.test(f.name) || f.name.startsWith('.')) bad(`a file name: ${JSON.stringify(f?.name)}`);
    if (!Number.isInteger(f.size) || f.size! <= 0) bad(`${f.name}: size ${f.size}`);
    if (typeof f.sha256 !== 'string' || !/^[0-9a-f]{64}$/.test(f.sha256)) bad(`${f.name}: SHA-256 ${f.sha256}`);
    return { name: f.name!, size: f.size!, sha256: f.sha256! };
  });
  if (files.filter((f) => FPGA_NAME.test(f.name)).length > 1) bad('more than one FPGA image');
  return { tag: o!.tag!, version: o!.version!, files };
}

export const releaseEntry = (rel: Release, what: 'app.bin' | 'install.bin' | 'fpga') =>
  rel.files.find((f) => (what === 'fpga' ? FPGA_NAME.test(f.name) : f.name === what));

export async function sha256(b: Uint8Array) {
  const d = new Uint8Array(await crypto.subtle.digest('SHA-256', b as Uint8Array<ArrayBuffer>));
  return Array.from(d, (x) => x.toString(16).padStart(2, '0')).join('');
}

// Revalidated each time: Pages caches for 10 minutes, and a new release.json beside an old file would fail its check
const get = (fetchFn: Fetch, url: string) => fetchFn(url, { cache: 'no-cache' });

// The page's release, or null when it carries none (a local build without public/release/)
export async function fetchRelease(base = RELEASE_DIR, fetchFn: Fetch = fetch): Promise<Release | null> {
  const res = await get(fetchFn, `${base}release.json`);
  if (res.status === 404) return null;
  if (!res.ok) throw new UpdateError(`release.json: HTTP ${res.status}`);
  return parseRelease(await res.json().catch(() => null));
}

// One file of the release, refused unless its size and SHA-256 are release.json's
export async function fetchReleaseFile(entry: ReleaseFile, base = RELEASE_DIR, fetchFn: Fetch = fetch): Promise<Uint8Array> {
  const res = await get(fetchFn, base + entry.name);
  if (!res.ok) throw new UpdateError(`${entry.name}: HTTP ${res.status} from this page`);
  const data = new Uint8Array(await res.arrayBuffer());
  if (data.length !== entry.size) throw new UpdateError(`${entry.name}: ${data.length} bytes, the release says ${entry.size}: nothing sent. Reload the page`);
  if ((await sha256(data)) !== entry.sha256) throw new UpdateError(`${entry.name}: its SHA-256 differs from the release's: nothing sent. Reload the page`);
  return data;
}

// The update's files: app.bin and the FPGA image if the release has one, checked and checked against each other
export async function releaseUpdateFiles(rel: Release, base = RELEASE_DIR, fetchFn: Fetch = fetch): Promise<Files> {
  const app = releaseEntry(rel, 'app.bin'), fpga = releaseEntry(rel, 'fpga');
  if (!app) throw new UpdateError(`release ${rel.tag} has no app.bin`);
  const data = [await fetchReleaseFile(app, base, fetchFn)];
  if (fpga) data.push(await fetchReleaseFile(fpga, base, fetchFn));
  return sortFiles(data);
}

export type Plan = { idn: string; running: string; fpgaRuns: boolean; send: Uint8Array[] };

// What the scope needs of FILES (release VERSION): the firmware unless *IDN? names that version, the FPGA image unless
// the FPGA runs its build. Nothing to send: up to date. A scope in its loader gets everything
export async function planUpdate(files: Files, version: string, open: Opener): Promise<Plan> {
  const p = await open(10000);
  try {
    const idn = await query(p, '*IDN?');
    const all = [files.app, files.fpga].filter((f) => f !== undefined);
    if (isLoader(idn)) return { idn, running: '', fpgaRuns: false, send: all };
    if (!isFreeHds(idn)) throw new UpdateError(`not a FreeHDS scope: ${idn}`);
    const running = idn.split(',')[3] ?? '';
    const fpgaRuns = files.fpga ? await runs(p, fpgaPackage(files.fpga).build) : true;
    const send = [...(files.app && running !== version ? [files.app] : []), ...(files.fpga && !fpgaRuns ? [files.fpga] : [])];
    return { idn, running, fpgaRuns, send };
  } finally {
    await p.close();
  }
}
