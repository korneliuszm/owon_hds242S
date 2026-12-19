// The flasher's one page: the two ways FreeHDS gets onto an HDS25S, each opening its dialog (docs/web-flasher.md).
import { Cable, Cpu } from 'lucide-react';
import type { ReactNode } from 'react';
import { usbAvailable } from './fw/webusb';
import { FwUpdateDialog, openFwUpdate } from './views/FwUpdate';
import { openSwdInstall, SwdInstallDialog } from './views/SwdInstall';

function Action({ icon, title, onClick, children }: { icon: ReactNode; title: string; onClick: () => void; children: ReactNode }) {
  return (
    <button onClick={onClick}
      className="flex flex-col gap-2 rounded-lg border border-border bg-panel p-5 text-left transition-colors hover:border-accent">
      <span className="flex items-center gap-2 text-sm font-semibold">{icon} {title}</span>
      <span className="text-sm text-muted">{children}</span>
    </button>
  );
}

export function App() {
  return (
    <main className="mx-auto flex min-h-dvh max-w-3xl flex-col gap-6 p-6">
      <header>
        <h1 className="text-lg font-semibold">FreeHDS flasher</h1>
        <p className="mt-1 text-sm text-muted">
          Puts FreeHDS, open-source firmware for the Owon HDS25S, onto the scope from the browser. No drivers, no Python.
        </p>
      </header>
      {!usbAvailable() && (
        <p className="rounded-md border border-amber/40 bg-amber/10 p-3 text-sm text-amber">
          This page needs WebUSB: use Chrome or Edge on a desktop computer.
        </p>
      )}
      <div className="grid gap-4 sm:grid-cols-2">
        <Action icon={<Cpu size={16} className="text-accent" />} title="Update over USB" onClick={openFwUpdate}>
          For a scope already on FreeHDS: plug it in over USB and pick <b className="text-fg">app.bin</b>. The scope's
          loader takes the image, checks it and starts it.
        </Action>
        <Action icon={<Cable size={16} className="text-accent" />} title="First install with a debug probe" onClick={openSwdInstall}>
          For a scope on Owon's firmware: a CMSIS-DAP probe (such as the Raspberry Pi Debug Probe) on its SWD pads backs
          up the whole flash, then installs <b className="text-fg">install.bin</b>. Also the way back to stock.
        </Action>
      </div>
      <footer className="mt-auto text-xs text-muted">
        Linux needs a udev rule for the scope (1209:0002) and the probe. Build {__FLASHER_BUILD__}.
      </footer>
      <FwUpdateDialog />
      <SwdInstallDialog />
    </main>
  );
}
