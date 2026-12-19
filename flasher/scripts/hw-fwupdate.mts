// The flasher's USB update (src/fw/update.ts, webusb.ts) on a real scope: node-usb's WebUSB stands in for the browser's.
// Run: `npm run hw:fwupdate -- ../build/app.bin` (scope on USB; nothing else holding its vendor interface).
import { readFileSync } from 'node:fs';
import { WebUSB } from 'usb';
import { crc32, hex8, update } from '../src/fw/update.ts';
import { isScope, SCOPE_USB, usbOpener } from '../src/fw/webusb.ts';

const path = process.argv[2];
if (!path) throw new Error('usage: npm run hw:fwupdate -- <app.bin>');
const img = new Uint8Array(readFileSync(path));
console.log(`${path}: ${img.length} bytes, CRC-32 ${hex8(crc32(img))}`);

const usb = new WebUSB({ allowedDevices: SCOPE_USB }) as unknown as USB;
const [dev] = (await usb.getDevices()).filter((d) => isScope(d));
if (!dev) throw new Error('no FreeHDS scope (1209:0002) on USB');
console.log(`scope ${dev.productName ?? '?'}, serial ${dev.serialNumber}`);

let shown = -1;
const t0 = Date.now();
const idn = await update(img, usbOpener(usb, dev.serialNumber), {
  log: (t) => console.log(t),
  progress: (d, t) => {
    const p = Math.floor((d * 10) / t);
    if (p !== shown) { shown = p; console.log(`${p * 10} %`); }
  },
});
console.log(`done in ${((Date.now() - t0) / 1000).toFixed(1)} s: ${idn}`);
process.exit(0); // node-usb keeps its event loop alive
