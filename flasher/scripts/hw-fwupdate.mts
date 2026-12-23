// The flasher's USB update (src/fw/update.ts, fpga.ts, webusb.ts) on a real scope: node-usb's WebUSB stands in for the browser's.
// Run: `npm run hw:fwupdate -- ../build/app.bin [fpga.bin]` (either or both; scope on USB, nothing else holding its vendor interface).
import { readFileSync } from 'node:fs';
import { WebUSB } from 'usb';
import { sendAll } from '../src/fw/fpga.ts';
import { crc32, hex8 } from '../src/fw/update.ts';
import { isScope, SCOPE_USB, usbOpener } from '../src/fw/webusb.ts';

const paths = process.argv.slice(2);
if (!paths.length || paths.length > 2) throw new Error('usage: npm run hw:fwupdate -- <app.bin> [<fpga.bin>] (either or both)');
const files = paths.map((p) => new Uint8Array(readFileSync(p)));
paths.forEach((p, i) => console.log(`${p}: ${files[i].length} bytes, CRC-32 ${hex8(crc32(files[i]))}`));

const usb = new WebUSB({ allowedDevices: SCOPE_USB }) as unknown as USB;
const [dev] = (await usb.getDevices()).filter((d) => isScope(d));
if (!dev) throw new Error('no FreeHDS scope (1209:0002) on USB');
console.log(`scope ${dev.productName ?? '?'}, serial ${dev.serialNumber}`);

let shown = -1;
const t0 = Date.now();
const res = await sendAll(files, usbOpener(usb, dev.serialNumber), {
  log: (t) => console.log(t),
  progress: (d, t) => {
    const p = Math.floor((d * 10) / t);
    if (p !== shown) { shown = p; console.log(`${p * 10} %`); }
  },
  stage: (s) => { shown = -1; console.log(s); },
});
console.log(`done in ${((Date.now() - t0) / 1000).toFixed(1)} s: ${res.idn ?? ''}${res.image ? ` FPGA image: ${res.image.text}` : ''}`);
process.exit(0); // node-usb keeps its event loop alive
