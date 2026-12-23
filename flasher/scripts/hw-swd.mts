// The flasher's SWD code (src/swd/) on a real probe and scope, node-usb's WebUSB standing in for the browser's. Read only:
// `npm run hw:swd -- info`, `-- backup <out.bin>` (writes out.bin and out.json) or `-- full <folder>` (the files of
// tools/re/backup.py, for its --check). Only `full` halts the core, and starts the scope over at the end.
import { mkdirSync, writeFileSync } from 'node:fs';
import { WebUSB } from 'usb';
import { Dap } from '../src/swd/dap.ts';
import { Swd } from '../src/swd/adi.ts';
import { backup, contact, identify, SWD_HZ } from '../src/swd/gd32.ts';
import { fullBackup } from '../src/swd/spiflash.ts';
import { openProbe, PI_PROBE } from '../src/swd/webusb.ts';

const [cmd, out] = process.argv.slice(2);
if (cmd !== 'info' && !((cmd === 'backup' || cmd === 'full') && out)) throw new Error('usage: npm run hw:swd -- info | backup <out.bin> | full <folder>');

const usb = new WebUSB({ allowedDevices: [PI_PROBE] }) as unknown as USB;
const [dev] = await usb.getDevices();
if (!dev) throw new Error('no debug probe (2E8A:000C) on USB');
const { transport, name } = await openProbe(dev);
try {
  const dap = new Dap(transport);
  await dap.init();
  console.log(`probe: ${name} (${dap.product}), packets ${dap.packetSize} B x ${dap.packetCount}`);
  const sw = new Swd(dap);
  const hz = Number(process.env.SWD_HZ ?? SWD_HZ); // SWD_HZ=2000000 to try another clock
  await sw.connect(hz);
  console.log(`SWD clock ${hz / 1000} kHz`);
  console.log(`DPIDR 0x${sw.dpidr.toString(16)}, AP IDR 0x${sw.apidr.toString(16)}`);
  console.log(`core: ${await contact(sw, { log: (s) => console.log(s), progress: () => {} })}`);
  const t = await identify(sw);
  console.log(`DBGMCU_IDCODE ${t.idcode}, unit ${t.uid}, app range: ${t.app}`);
  if (cmd === 'backup') {
    const t0 = Date.now();
    let shown = -1;
    const { flash, meta } = await backup(sw, {
      log: (s) => console.log(s),
      progress: (_, d, n) => { const p = Math.floor((d * 10) / n); if (p !== shown) { shown = p; console.log(`${p * 10} %`); } },
    });
    writeFileSync(out, flash);
    writeFileSync(out.replace(/\.bin$/, '') + '.json', JSON.stringify(meta, null, 2) + '\n');
    console.log(`${out}: ${flash.length} bytes in ${((Date.now() - t0) / 1000).toFixed(1)} s, sha256 ${meta.sha256}`);
  }
  if (cmd === 'full') {
    const t0 = Date.now();
    let shown = '';
    const { files } = await fullBackup(sw, {
      log: (s) => console.log(s),
      progress: (what, d, n) => { const p = `${what} ${Math.floor((d * 10) / n) * 10} %`; if (p !== shown) { shown = p; console.log(p); } },
    });
    mkdirSync(out, { recursive: true });
    for (const f of files) writeFileSync(`${out}/${f.name}`, f.data, { flag: 'wx' }); // never over an earlier one
    console.log(`${out}: ${files.length} files in ${((Date.now() - t0) / 1000).toFixed(1)} s`);
  }
  await dap.disconnect();
} finally {
  await transport.close();
}
process.exit(0); // node-usb keeps its event loop alive
