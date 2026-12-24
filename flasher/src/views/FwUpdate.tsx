// FreeHDS firmware update over USB through the scope's loader (fw/update.ts), and FreeHDS's FPGA image to the running
// firmware, which installs it by itself (fw/fpga.ts; FreeHDS docs/web-flasher.md). The latest release's files come with
// the page (fw/release.ts); picking files stays for builds of one's own. Its own WebUSB connection to the scope.
import { Cpu, FileUp, Loader2, X } from 'lucide-react';
import { create } from 'zustand';
import { firmwareMap, fpgaPackage, isFpgaFile, sendAll, sortFiles, type Files, type Installed } from '../fw/fpga';
import { fetchRelease, planUpdate, releaseEntry, releaseUpdateFiles, sha256, type Release } from '../fw/release';
import { crc32, hex8, vectorsOk, type Opener } from '../fw/update';
import { pickScope, usbAvailable, usbOpener } from '../fw/webusb';
import { Btn } from '../ui';

type Picked = { name: string; data: Uint8Array; crc: string; sha: string; what: string };
type Phase = 'pick' | 'running' | 'done' | 'failed';
type RelState = 'loading' | 'none' | 'ready' | 'failed';
type FwState = {
  open: boolean; files: Picked[]; phase: Phase; log: string[]; pct: number; stage: string; watching: boolean; stop: boolean;
  part: 'firmware' | 'image'; version: string; image: Installed | null;
  own: boolean; // the user's own files instead of the release's
  rel: Release | null; relFiles: Files | null; relState: RelState; relError: string;
  running: string; upToDate: boolean; sentApp: boolean; // what the scope ran before, and what this run sent
};

const idle = {
  phase: 'pick' as Phase, log: [], pct: 0, stage: '', watching: false, stop: false, version: '', image: null,
  running: '', upToDate: false, sentApp: false,
};
// Its own store, as the SWD dialog's: the landing page opens it (openFwUpdate)
export const useFwUpdate = create<FwState>(() => ({
  open: false, files: [], part: 'firmware', own: false, rel: null, relFiles: null, relState: 'loading', relError: '', ...idle,
}));
const put = (s: Partial<FwState>) => useFwUpdate.setState(s);
const reset = () => put({ open: false, ...idle });
const say = (t: string) => put({ log: [...useFwUpdate.getState().log, t] });

// The release beside the page, its files checked against release.json before the button is offered
async function loadRelease() {
  put({ relState: 'loading', relError: '' });
  try {
    const rel = await fetchRelease();
    if (!rel) return put({ relState: 'none', own: true });
    put({ rel, relFiles: await releaseUpdateFiles(rel), relState: 'ready' });
  } catch (e) {
    put({ relState: 'failed', relError: (e as Error).message, own: true });
  }
}

export const openFwUpdate = () => {
  put({ open: true });
  if (useFwUpdate.getState().relState !== 'ready') void loadRelease();
};

// What a picked file is, by its contents
function describe(d: Uint8Array): string {
  if (isFpgaFile(d)) {
    try {
      const p = fpgaPackage(d);
      return `FPGA image, BUILD ${hex8(p.build)}, register map ${p.version}`;
    } catch (e) {
      return (e as Error).message;
    }
  }
  if (!vectorsOk(d)) return 'not a main image (app.bin): install.bin is for the first install with a probe';
  const map = firmwareMap(d);
  return `firmware (app.bin)${map === null ? ', takes no FPGA image' : `, FPGA register map ${map}`}`;
}

// Why the picked files can't go (null if they can)
function refusal(files: Picked[]): string | null {
  if (!files.length) return 'Choose a file';
  const app = files.find((f) => !isFpgaFile(f.data));
  if (app && !vectorsOk(app.data)) return `${app.name}: not a main image (app.bin). install.bin is for the first install with a probe.`;
  try {
    sortFiles(files.map((f) => f.data));
    return null;
  } catch (e) {
    return (e as Error).message;
  }
}

// Firmware first, then the FPGA image, its install followed (fpga.ts sendAll); ANYWAY: past the scope's Restore Stock
async function send(data: Uint8Array[], open: Opener, anyway: boolean) {
  const app = data.some((d) => !isFpgaFile(d));
  put({ phase: 'running', part: app ? 'firmware' : 'image', sentApp: app });
  const res = await sendAll(data, open, {
    log: say,
    progress: (d, t) => put({ pct: Math.floor((d * 100) / t) }),
    stage: (s) => put({ stage: s, pct: 0, watching: /^(Waiting for the scope to start|The scope installs|The scope restarts)/.test(s) }),
    stopped: () => useFwUpdate.getState().stop,
    firmware: (idn) => put({ part: 'image', version: idn.split(',')[3] ?? '' }),
  }, anyway);
  put({ phase: 'done', watching: false, version: res.idn?.split(',')[3] ?? '', image: res.image });
}

async function run(own: boolean, anyway = false) {
  let dev: USBDevice;
  try {
    dev = await pickScope(); // the user gesture: before anything awaits
  } catch {
    return; // chooser closed
  }
  const open = usbOpener(navigator.usb!, dev.serialNumber);
  put({ ...idle, phase: 'running', part: 'firmware', stage: 'Asking the scope what it runs' });
  try {
    const s = useFwUpdate.getState();
    // anyway: the second run after the firmware went, so the image alone
    if (own) return await send(s.files.map((f) => f.data).filter((d) => !anyway || isFpgaFile(d)), open, anyway);
    const plan = await planUpdate(s.relFiles!, s.rel!.version, open);
    put({ running: plan.running });
    say(plan.running ? `the scope runs FreeHDS ${plan.running}; the release is ${s.rel!.version}` : 'the scope is in its loader: it gets the whole release');
    if (plan.running && plan.fpgaRuns && s.relFiles!.fpga) say("its FPGA runs the release's image");
    if (!plan.send.length) return put({ phase: 'done', upToDate: true, stage: '' });
    await send(plan.send, open, anyway);
  } catch (e) {
    say(`failed: ${(e as Error).message}`);
    put({ phase: 'failed', watching: false });
  }
}

const Mono = ({ children }: { children: React.ReactNode }) => <span className="font-mono text-xs">{children}</span>;

function ReleaseBox({ rel, running }: { rel: Release; running: string }) {
  const fpga = releaseEntry(rel, 'fpga');
  const shown = [releaseEntry(rel, 'app.bin'), fpga].filter((f) => f !== undefined);
  return (
    <div className="mt-4 rounded-md border border-border p-3 text-sm">
      <p>
        Latest release: <b>FreeHDS {rel.version}</b>, firmware{fpga ? ' and FPGA image' : ' only (this release has no FPGA image)'}
        {running && <>; this scope runs <b>{running}</b></>}.
      </p>
      <dl className="mt-2 grid grid-cols-[auto_1fr] gap-x-3 gap-y-0.5">
        {shown.map((f) => (
          <div key={f.name} className="contents">
            <dt><Mono>{f.name}</Mono></dt>
            <dd className="truncate text-muted"><Mono>{f.size.toLocaleString()} bytes, SHA-256 {f.sha256}</Mono></dd>
          </div>
        ))}
      </dl>
      <p className="mt-1 text-xs text-muted">Both come with this page and were checked against the release's SHA-256.</p>
    </div>
  );
}

export function FwUpdateDialog() {
  const s = useFwUpdate();
  const { open, files, phase, log, pct, stage, watching, part, version, image, own, rel, relState, relError, running, upToDate, sentApp } = s;
  if (!open) return null;
  const busy = phase === 'running';
  const close = () => { if (!busy) reset(); };

  const choose = async (list: FileList | null) => {
    if (!list?.length) return;
    const picked = await Promise.all(Array.from(list).slice(0, 2).map(async (f) => {
      const data = new Uint8Array(await f.arrayBuffer());
      return { name: f.name, data, crc: hex8(crc32(data)), sha: await sha256(data), what: describe(data) };
    }));
    put({ files: picked, ...idle });
  };

  const why = own ? refusal(files) : relState === 'ready' ? null : 'no release';
  const fromRelease = relState === 'ready' && !own;
  const label = fromRelease ? `Update to ${rel!.version}` : 'Update';
  return (
    <div className="fixed inset-0 z-40 flex items-center justify-center bg-black/60 p-4" onClick={close}>
      <div className="max-h-[92dvh] w-full max-w-2xl overflow-auto rounded-lg border border-border bg-panel p-5" onClick={(e) => e.stopPropagation()} role="dialog" aria-labelledby="fwu-title">
        <div className="mb-3 flex items-center justify-between">
          <h2 id="fwu-title" className="flex items-center gap-2 text-sm font-semibold"><Cpu size={16} /> Update FreeHDS over USB</h2>
          <button aria-label="Close" onClick={close} disabled={busy} className="text-muted hover:text-fg disabled:opacity-40"><X size={16} /></button>
        </div>
        {!usbAvailable() ? (
          <p className="text-sm">This needs WebUSB: use Chrome or Edge on a desktop computer.</p>
        ) : (
          <>
            <ul className="list-disc space-y-1 pl-5 text-sm text-muted">
              <li><b className="text-fg">Leave the scope on</b> and plugged in until this says done.</li>
              <li>Firmware first, then the FPGA image (installed in a minute or two). Only what's missing is sent.</li>
              <li>Interrupted? Just run it again.</li>
            </ul>
            {relState === 'loading' && <p className="mt-4 flex items-center gap-2 text-sm"><Loader2 size={14} className="animate-spin" /> Getting the latest release…</p>}
            {relState === 'failed' && <p className="mt-4 text-sm text-amber">The release's files can't be used: {relError}</p>}
            {relState === 'none' && <p className="mt-4 text-sm text-muted">This page carries no release: choose your own files.</p>}
            {fromRelease && <ReleaseBox rel={rel!} running={running} />}
            {relState === 'ready' && (
              <button className="mt-2 text-xs text-muted underline hover:text-fg disabled:opacity-40" disabled={busy}
                onClick={() => put({ own: !own, ...idle })}>
                {own ? `Use the release (FreeHDS ${rel!.version}) instead` : 'Use my own files instead'}
              </button>
            )}
            {own && (
              <>
                <p className="mt-3 text-sm text-muted">
                  Pick <b className="text-fg">app.bin</b>, the <b className="text-fg">FPGA image</b>, or both (two files at once) from the same build.
                </p>
                <label className="mt-2 flex cursor-pointer items-center gap-2 rounded-md border border-dashed border-border p-3 text-sm hover:border-accent">
                  <FileUp size={16} className="shrink-0 text-accent" />
                  <span className="truncate">{files.length ? files.map((f) => f.name).join(', ') : 'Choose app.bin, the FPGA image, or both…'}</span>
                  <input type="file" accept=".bin,.fpga" multiple className="hidden" disabled={busy} onChange={(e) => void choose(e.target.files)} />
                </label>
                {files.map((f) => (
                  <dl key={f.name} className="mt-3 grid grid-cols-[auto_1fr] gap-x-3 gap-y-1 font-mono text-xs">
                    <dt className="text-muted">File</dt><dd className="truncate">{f.name}: {f.what}</dd>
                    <dt className="text-muted">Size</dt><dd>{f.data.length.toLocaleString()} bytes</dd>
                    <dt className="text-muted">CRC-32</dt><dd>{f.crc}</dd>
                    <dt className="text-muted">SHA-256</dt><dd className="overflow-x-auto whitespace-nowrap">{f.sha}</dd>
                  </dl>
                ))}
                {files.length > 0 && why && <p className="mt-3 text-sm text-amber">{why}</p>}
              </>
            )}
            {phase !== 'pick' && (
              <div className="mt-4">
                {stage && <p className="mb-1 text-sm">{stage}</p>}
                <div className="h-2 overflow-hidden rounded bg-canvas"><div className="h-full bg-accent transition-[width]" style={{ width: `${upToDate ? 100 : pct}%` }} /></div>
                <div className="mt-2 max-h-40 overflow-auto font-mono text-xs leading-5">
                  {log.map((l, i) => <div key={i} className="whitespace-nowrap">{l}</div>)}
                </div>
              </div>
            )}
            {phase === 'done' && (
              <div className="mt-3 space-y-1 text-sm">
                {upToDate && (
                  <p className="font-semibold text-success">
                    Up to date: the scope runs FreeHDS {running}{s.relFiles?.fpga ? " and the release's FPGA image" : ''}. Nothing was sent.
                  </p>
                )}
                {sentApp && <p className="font-semibold text-success">Done: FreeHDS {version || '(new version)'} is running.</p>}
                {!upToDate && !sentApp && running && <p>The firmware, FreeHDS {running}, is the release's already{image?.held ? '.' : ': only the FPGA image was sent.'}</p>}
                {image && <p className={image.done ? 'font-semibold text-success' : 'text-amber'}>FPGA image: {image.text}</p>}
                {image?.held && (
                  <div className="flex items-center gap-3">
                    <Btn onClick={() => void run(own, true)}>Install our FPGA image anyway</Btn>
                    <span className="text-xs text-muted">Ends the scope's choice of Owon's design.</span>
                  </div>
                )}
              </div>
            )}
            {phase === 'failed' && (
              <p className="mt-3 text-sm text-amber">
                {part === 'firmware'
                  ? 'The update did not finish. If the scope is in its loader (light blinking red and green), it stays there until an update succeeds: run it again.'
                  : `${sentApp ? `The firmware update is done: FreeHDS ${version || '(new version)'} runs. ` : ''}The FPGA image was not stored. The scope keeps nothing of a transfer cut short and goes on with the FPGA image it has: run it again (${own ? 'the FPGA image alone is enough' : 'only what is missing is sent'}).`}
              </p>
            )}
            <div className="mt-4 flex justify-end gap-2">
              {phase === 'done' ? (
                <Btn onClick={close}>Close</Btn>
              ) : watching ? (
                <Btn onClick={() => put({ stop: true })}>Stop watching (the scope goes on)</Btn>
              ) : (
                <>
                  <Btn onClick={close} disabled={busy}>Cancel</Btn>
                  <Btn tone="accent" onClick={() => void run(own)} disabled={!!why || busy}>
                    {busy ? <><Loader2 size={13} className="animate-spin" /> Updating…</> : phase === 'failed' ? 'Try again' : label}
                  </Btn>
                </>
              )}
            </div>
          </>
        )}
      </div>
    </div>
  );
}
