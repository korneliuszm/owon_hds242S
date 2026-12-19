// First install of FreeHDS with an SWD debug probe (CMSIS-DAP v2 over WebUSB), as tools/re/mcuflash.py: backup,
// install.bin, back to stock (src/swd/; FreeHDS docs/web-flasher.md). Its own USB connection, to the probe.
import { ArchiveRestore, Cable, FileUp, HardDriveDownload, Loader2, X } from 'lucide-react';
import { create } from 'zustand';
import wiring from '../assets/swd-wiring.jpg';
import { Swd } from '../swd/adi';
import { Dap, type Transport } from '../swd/dap';
import {
  backup, backupName, checkDump, checkInstall, checkRestore, identify, install, restore, sha256, SWD_HZ,
  type Report, type RestoreCheck, type Target,
} from '../swd/gd32';
import { openProbe, pickProbe } from '../swd/webusb';
import { Btn, download } from '../ui';

type Busy = null | 'connect' | 'backup' | 'install' | 'check' | 'restore';
type Picked = { name: string; data: Uint8Array; sha: string };
type SwdState = {
  open: boolean; busy: Busy; probe: string; target: Target | null;
  saved: { uid: string; sha: string } | null; // the backup of this session
  image: (Picked & { problems: string[] }) | null;
  dump: (Picked & { problem: string | null; check: RestoreCheck | null }) | null;
  confirm: boolean; log: string[]; phase: string; pct: number; done: '' | 'install' | 'restore'; error: string;
};

// Its own store, outside the component: the steps below run outside it and report into it
const swdInitial = (): Omit<SwdState, 'open'> => ({
  busy: null, probe: '', target: null, saved: null, image: null, dump: null, confirm: false, log: [], phase: '', pct: 0, done: '', error: '',
});
const useSwd = create<SwdState>(() => ({ open: false, ...swdInitial() }));
export const openSwdInstall = () => useSwd.setState({ open: true });
const put = (s: Partial<SwdState>) => useSwd.setState(s);
const say = (t: string) => put({ log: [...useSwd.getState().log, t] });
const report: Report = { log: say, progress: (phase, d, n) => put({ phase, pct: Math.floor((d * 100) / n) }) };

let conn: { transport: Transport; dap: Dap; sw: Swd } | null = null;

async function dropProbe() {
  const c = conn;
  conn = null;
  if (!c) return;
  await c.dap.disconnect().catch(() => {});
  await c.transport.close();
}

// Runs one step: busy while it runs, its error shown after
async function step(what: Exclude<Busy, null>, fn: (sw: Swd) => Promise<void>) {
  put({ busy: what, error: '', done: '', phase: '', pct: 0 });
  try {
    if (!conn) throw new Error('connect the probe first');
    await fn(conn.sw);
  } catch (e) {
    say(`failed: ${(e as Error).message}`);
    put({ error: (e as Error).message });
  } finally {
    put({ busy: null });
  }
}

async function connect() {
  let dev: USBDevice;
  try {
    dev = await pickProbe(); // the user's click: before anything awaits
  } catch {
    return; // chooser closed
  }
  await dropProbe();
  put({ busy: 'connect', error: '', done: '', target: null, log: [] });
  try {
    const { transport, name } = await openProbe(dev);
    const dap = new Dap(transport);
    conn = { transport, dap, sw: new Swd(dap) };
    await dap.init();
    await conn.sw.connect(SWD_HZ);
    const target = await identify(conn.sw);
    put({ probe: `${name.replace(/\s*\([^)]*$/, '')} (${dap.product})`, target }); // its USB name may end cut off
    say(`unit ${target.uid}: ${target.app}`);
  } catch (e) {
    await dropProbe();
    put({ error: (e as Error).message });
  } finally {
    put({ busy: null });
  }
}

const runBackup = () => step('backup', async (sw) => {
  const { flash, meta } = await backup(sw, report);
  download(backupName(meta.uid, 'bin'), new Blob([flash as Uint8Array<ArrayBuffer>], { type: 'application/octet-stream' }));
  download(backupName(meta.uid, 'json'), new Blob([JSON.stringify(meta, null, 2) + '\n'], { type: 'application/json' }));
  put({ saved: { uid: meta.uid, sha: meta.sha256 } });
  say(`saved ${backupName(meta.uid, 'bin')} and .json`);
});

const finish = async (done: 'install' | 'restore') => {
  await dropProbe();
  put({ done, target: null });
};

const runInstall = () => step('install', async (sw) => {
  const { image, saved } = useSwd.getState();
  await install(sw, image!.data, saved?.uid ?? null, report);
  await finish('install');
});

const runCheck = () => step('check', async (sw) => {
  const d = useSwd.getState().dump!;
  const check = await checkRestore(sw, d.data, report);
  put({ dump: { ...d, check }, confirm: false });
  say(`bootloader ${check.bootMatch ? 'matches' : 'DIFFERS'}; app range ${check.appMatch ? 'already matches the dump' : 'differs from the dump'}`);
});

const runRestore = () => step('restore', async (sw) => {
  const { dump, saved } = useSwd.getState();
  await restore(sw, dump!.data, saved?.uid ?? null, report);
  await finish('restore');
});

async function pick(f: File | undefined): Promise<Picked | null> {
  if (!f) return null;
  const data = new Uint8Array(await f.arrayBuffer());
  return { name: f.name, data, sha: await sha256(data) };
}

function close() {
  if (useSwd.getState().busy) return;
  void dropProbe();
  useSwd.setState({ open: false, ...swdInitial() });
}

function Section({ n, title, children }: { n: number; title: string; children: React.ReactNode }) {
  return (
    <section className="mt-4 border-t border-border pt-3">
      <h3 className="text-sm font-semibold">{n}. {title}</h3>
      {children}
    </section>
  );
}

const WiringImage = () => (
  <img src={wiring} width={1180} height={1090} className="mt-2 h-auto w-full rounded-md border border-border"
    alt="The scope's 8-pad MCU header, top to bottom: 3V3, TRST, TDI, JMS, CLK, TDO, NRST, unlabeled. Wire the probe's SWDIO to JMS, SWCLK to CLK and GND to the unlabeled pad; do not connect the other pads." />
);

function FilePick({ label, file, disabled, onPick }: { label: string; file: Picked | null; disabled: boolean; onPick: (f: File | undefined) => void }) {
  return (
    <>
      <label className="mt-2 flex cursor-pointer items-center gap-2 rounded-md border border-dashed border-border p-2.5 text-sm hover:border-accent">
        <FileUp size={16} className="shrink-0 text-accent" />
        <span className="truncate">{file ? file.name : label}</span>
        <input type="file" accept=".bin" className="hidden" disabled={disabled} onChange={(e) => onPick(e.target.files?.[0])} />
      </label>
      {file && (
        <dl className="mt-2 grid grid-cols-[auto_1fr] gap-x-3 gap-y-0.5 font-mono text-xs">
          <dt className="text-muted">Size</dt><dd>{file.data.length.toLocaleString()} bytes</dd>
          <dt className="text-muted">SHA-256</dt><dd className="overflow-x-auto whitespace-nowrap">{file.sha}</dd>
        </dl>
      )}
    </>
  );
}

const PHASE: Record<string, string> = { read: 'Reading', erase: 'Erasing', program: 'Programming', verify: 'Verifying' };

export function SwdInstallDialog() {
  const s = useSwd();
  if (!s.open) return null;
  const { busy, target, saved, image, dump } = s;
  const live = !!target && !busy;
  const backedUp = !!saved && saved.uid === target?.uid;
  const imageOk = !!image && !image.problems.length;
  return (
    <div className="fixed inset-0 z-40 flex items-center justify-center bg-black/60 p-4" onClick={close}>
      <div className="max-h-[92dvh] w-full max-w-2xl overflow-auto rounded-lg border border-border bg-panel p-5" onClick={(e) => e.stopPropagation()} role="dialog" aria-labelledby="swd-title">
        <div className="flex items-center justify-between">
          <h2 id="swd-title" className="flex items-center gap-2 text-sm font-semibold"><Cable size={16} /> First install with a debug probe (SWD)</h2>
          <button aria-label="Close" onClick={close} disabled={!!busy} className="text-muted hover:text-fg disabled:opacity-40"><X size={16} /></button>
        </div>
        {!navigator.usb ? (
          <p className="mt-3 text-sm">This needs WebUSB: use Chrome or Edge on a desktop computer.</p>
        ) : (
          <>
            <p className="mt-2 text-sm text-muted">
              For a scope on Owon's firmware: back it up, then install FreeHDS's <b className="text-fg">install.bin</b>. Only
              {' '}0x0800C800-0x0807CFFF is written; Owon's bootloader and the unit's calibration pages are never touched.
              Later updates go over USB without the probe.
            </p>
            <Section n={1} title="Wire the probe and connect">
              {/* Hidden once connected, so the steps and the log stay in view */}
              {target ? (
                <details className="mt-2 text-sm text-muted">
                  <summary className="cursor-pointer">Show wiring</summary>
                  <WiringImage />
                </details>
              ) : <WiringImage />}
              {!target && <p className="mt-2 text-sm">The scope must be switched on. Wire GND to the probe's GND pin, not to an I/O pin set low.</p>}
              <Btn tone="accent" className="mt-2" onClick={() => void connect()} disabled={!!busy}>
                {busy === 'connect' ? <><Loader2 size={13} className="animate-spin" /> Connecting…</> : target ? 'Connect again' : 'Connect probe'}
              </Btn>
              {target && (
                <dl className="mt-2 grid grid-cols-[auto_1fr] gap-x-3 gap-y-0.5 font-mono text-xs">
                  <dt className="text-muted">Probe</dt><dd className="truncate">{s.probe}</dd>
                  <dt className="text-muted">DPIDR</dt><dd>{target.dpidr} (MCU {target.idcode})</dd>
                  <dt className="text-muted">Unit ID</dt><dd>{target.uid}</dd>
                  <dt className="text-muted">App range</dt><dd>{target.app}</dd>
                </dl>
              )}
            </Section>
            <Section n={2} title="Back up this unit">
              <p className="mt-1 text-sm text-muted">Reads all 512 KB twice and saves <span className="font-mono">hds25s-&lt;unit ID&gt;-flash.bin</span> and
                {' '}<span className="font-mono">.json</span>. Keep both: they are the only way back to stock. About 15 seconds.</p>
              <Btn className="mt-2" onClick={() => void runBackup()} disabled={!live}>
                {busy === 'backup' ? <><Loader2 size={13} className="animate-spin" /> Reading…</> : <><HardDriveDownload size={13} /> Back up</>}
              </Btn>
              {backedUp && <p className="mt-2 overflow-x-auto whitespace-nowrap font-mono text-xs text-success">Saved: sha256 {saved.sha}</p>}
            </Section>
            <Section n={3} title="Install FreeHDS">
              <FilePick label="Choose install.bin…" file={image} disabled={!!busy}
                onPick={(f) => void pick(f).then((p) => p && put({ image: { ...p, problems: checkInstall(p.data) } }))} />
              {image && (imageOk
                ? <p className="mt-2 text-sm text-success">A complete install image: stage 0, loader, main image.</p>
                : <ul className="mt-2 list-disc pl-5 text-sm text-amber">{image.problems.map((p) => <li key={p}>{p}</li>)}</ul>)}
              <div className="mt-2 flex items-center gap-3">
                <Btn tone="accent" onClick={() => void runInstall()} disabled={!live || !backedUp || !imageOk}>
                  {busy === 'install' ? <><Loader2 size={13} className="animate-spin" /> Installing…</> : 'Install'}
                </Btn>
                {target && !backedUp && <span className="text-xs text-muted">Back up this unit first.</span>}
              </div>
            </Section>
            <Section n={4} title="Restore stock firmware">
              <p className="mt-1 text-sm text-muted">From this unit's backup: writes the dump's app range back, with the same checks.</p>
              <FilePick label="Choose hds25s-…-flash.bin…" file={dump} disabled={!!busy}
                onPick={(f) => void pick(f).then((p) => p && put({ dump: { ...p, problem: checkDump(p.data), check: null }, confirm: false }))} />
              {dump?.problem && <p className="mt-2 text-sm text-amber">{dump.problem}</p>}
              {dump?.check && (
                <p className={`mt-2 text-sm ${dump.check.bootMatch ? '' : 'text-amber'}`}>
                  {dump.check.bootMatch ? 'Bootloader matches this unit. ' : "The dump's bootloader differs from this unit's: not a dump of this scope. "}
                  {dump.check.bootMatch && (dump.check.appMatch ? 'The app range already holds this dump.' : 'The app range differs from the dump.')}
                </p>
              )}
              <div className="mt-2 flex flex-wrap items-center gap-3">
                <Btn onClick={() => void runCheck()} disabled={!live || !dump || !!dump.problem}>{busy === 'check' ? <><Loader2 size={13} className="animate-spin" /> Checking…</> : 'Check'}</Btn>
                {dump?.check?.bootMatch && (
                  <label className="flex items-center gap-1.5 text-sm">
                    <input type="checkbox" checked={s.confirm} disabled={!!busy} onChange={(e) => put({ confirm: e.target.checked })} /> Replace the app range with the dump's
                  </label>
                )}
                <Btn tone="danger" onClick={() => void runRestore()} disabled={!live || !backedUp || !dump?.check?.bootMatch || !s.confirm}>
                  {busy === 'restore' ? <><Loader2 size={13} className="animate-spin" /> Restoring…</> : <><ArchiveRestore size={13} /> Restore</>}
                </Btn>
              </div>
            </Section>
            {(busy || s.log.length > 0) && (
              <div className="mt-4 border-t border-border pt-3">
                {busy && busy !== 'connect' && (
                  <>
                    <div className="mb-1 text-xs text-muted">{PHASE[s.phase] ?? 'Working'}… {s.pct} %</div>
                    <div className="h-2 overflow-hidden rounded bg-canvas"><div className="h-full bg-accent transition-[width]" style={{ width: `${s.pct}%` }} /></div>
                  </>
                )}
                <div className="mt-2 max-h-40 overflow-auto font-mono text-xs leading-5">
                  {s.log.map((l, i) => <div key={i} className="whitespace-nowrap">{l}</div>)}
                </div>
              </div>
            )}
            {s.error && <p className="mt-3 text-sm text-amber">{s.error}</p>}
            {s.done === 'install' && (
              <p className="mt-3 text-sm font-semibold text-success">Done: disconnect the probe; the scope starts FreeHDS. Later updates go over USB (Update over USB).</p>
            )}
            {s.done === 'restore' && <p className="mt-3 text-sm font-semibold text-success">Done: stock firmware restored and started. Disconnect the probe.</p>}
            <div className="mt-4 flex justify-end">
              <Btn onClick={close} disabled={!!busy}>Close</Btn>
            </div>
          </>
        )}
      </div>
    </div>
  );
}
