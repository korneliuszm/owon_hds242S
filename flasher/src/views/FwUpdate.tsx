// FreeHDS firmware update over USB through the scope's loader (fw/update.ts; FreeHDS docs/web-flasher.md).
// Its own WebUSB connection to the scope's vendor interface; nothing else on the page uses the scope.
import { Cpu, FileUp, Loader2, X } from 'lucide-react';
import { create } from 'zustand';
import { crc32, hex8, update, vectorsOk } from '../fw/update';
import { pickScope, usbAvailable, usbOpener } from '../fw/webusb';
import { Btn } from '../ui';

type Picked = { name: string; img: Uint8Array; crc: string; sha: string };
type Phase = 'pick' | 'running' | 'done' | 'failed';
type FwState = { open: boolean; file: Picked | null; phase: Phase; log: string[]; pct: number; version: string };

// Its own store, as the SWD dialog's: the landing page opens it (openFwUpdate)
export const useFwUpdate = create<FwState>(() => ({ open: false, file: null, phase: 'pick', log: [], pct: 0, version: '' }));
export const openFwUpdate = () => useFwUpdate.setState({ open: true });
const put = (s: Partial<FwState>) => useFwUpdate.setState(s);
const reset = () => put({ open: false, phase: 'pick', log: [], pct: 0, version: '' });

async function sha256(b: Uint8Array) {
  const d = new Uint8Array(await crypto.subtle.digest('SHA-256', b as Uint8Array<ArrayBuffer>));
  return Array.from(d, (x) => x.toString(16).padStart(2, '0')).join('');
}

export function FwUpdateDialog() {
  const { open, file, phase, log, pct, version } = useFwUpdate();
  if (!open) return null;
  const busy = phase === 'running';
  const close = () => { if (!busy) reset(); };
  const say = (t: string) => put({ log: [...useFwUpdate.getState().log, t] });

  const choose = async (f: File | undefined) => {
    if (!f) return;
    const img = new Uint8Array(await f.arrayBuffer());
    put({ file: { name: f.name, img, crc: hex8(crc32(img)), sha: await sha256(img) }, phase: 'pick', log: [], pct: 0 });
  };

  const run = async () => {
    if (!file) return;
    let dev: USBDevice;
    try {
      dev = await pickScope(); // the user gesture: before anything awaits
    } catch {
      return; // chooser closed
    }
    put({ phase: 'running', log: [], pct: 0, version: '' });
    try {
      const idn = await update(file.img, usbOpener(navigator.usb!, dev.serialNumber), {
        log: say,
        progress: (d, t) => put({ pct: Math.floor((d * 100) / t) }),
      });
      put({ phase: 'done', version: idn.split(',')[3] ?? '' });
    } catch (e) {
      say(`failed: ${(e as Error).message}`);
      put({ phase: 'failed' });
    }
  };

  const linked = file && vectorsOk(file.img);
  return (
    <div className="fixed inset-0 z-40 flex items-center justify-center bg-black/60 p-4" onClick={close}>
      <div className="w-full max-w-2xl rounded-lg border border-border bg-panel p-5" onClick={(e) => e.stopPropagation()} role="dialog" aria-labelledby="fwu-title">
        <div className="mb-3 flex items-center justify-between">
          <h2 id="fwu-title" className="flex items-center gap-2 text-sm font-semibold"><Cpu size={16} /> Update FreeHDS over USB</h2>
          <button aria-label="Close" onClick={close} disabled={busy} className="text-muted hover:text-fg disabled:opacity-40"><X size={16} /></button>
        </div>
        {!usbAvailable() ? (
          <p className="text-sm">This needs WebUSB: use Chrome or Edge on a desktop computer.</p>
        ) : (
          <>
            <p className="text-sm text-muted">
              Pick <b className="text-fg">app.bin</b> from a FreeHDS release. The scope switches to its loader, takes the image,
              checks it and starts it. If anything stops the update, the loader stays in charge (Play/Pause light blinking red and
              green): just run it again. Keep the USB cable in until it says done. The first time, the browser asks once
              to let this page use the scope's USB.
            </p>
            <label className="mt-4 flex cursor-pointer items-center gap-2 rounded-md border border-dashed border-border p-3 text-sm hover:border-accent">
              <FileUp size={16} className="shrink-0 text-accent" />
              <span className="truncate">{file ? file.name : 'Choose app.bin…'}</span>
              <input type="file" accept=".bin" className="hidden" disabled={busy} onChange={(e) => void choose(e.target.files?.[0])} />
            </label>
            {file && (
              <dl className="mt-3 grid grid-cols-[auto_1fr] gap-x-3 gap-y-1 font-mono text-xs">
                <dt className="text-muted">Size</dt><dd>{file.img.length.toLocaleString()} bytes</dd>
                <dt className="text-muted">CRC-32</dt><dd>{file.crc}</dd>
                <dt className="text-muted">SHA-256</dt><dd className="overflow-x-auto whitespace-nowrap">{file.sha}</dd>
              </dl>
            )}
            {file && !linked && (
              <p className="mt-3 text-sm text-amber">This is not a main image (app.bin). install.bin is for the first install with a probe.</p>
            )}
            {phase !== 'pick' && (
              <div className="mt-4">
                <div className="h-2 overflow-hidden rounded bg-canvas"><div className="h-full bg-accent transition-[width]" style={{ width: `${pct}%` }} /></div>
                <div className="mt-2 max-h-40 overflow-auto font-mono text-xs leading-5">
                  {log.map((l, i) => <div key={i} className="whitespace-nowrap">{l}</div>)}
                </div>
              </div>
            )}
            {phase === 'done' && (
              <p className="mt-3 text-sm font-semibold text-success">Done: FreeHDS {version || '(new version)'} is running.</p>
            )}
            {phase === 'failed' && <p className="mt-3 text-sm text-amber">The update did not finish. The scope stays in its loader until an update succeeds: run it again.</p>}
            <div className="mt-4 flex justify-end gap-2">
              {phase === 'done' ? (
                <Btn onClick={close}>Close</Btn>
              ) : (
                <>
                  <Btn onClick={close} disabled={busy}>Cancel</Btn>
                  <Btn tone="accent" onClick={() => void run()} disabled={!linked || busy}>
                    {busy ? <><Loader2 size={13} className="animate-spin" /> Updating…</> : phase === 'failed' ? 'Try again' : 'Update'}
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
