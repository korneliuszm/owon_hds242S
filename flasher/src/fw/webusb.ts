// WebUSB pipe to a FreeHDS scope's vendor interface (FreeHDS src/usb.c, usb_comp.c: class 0xFF, bulk).
// Main image and loader share 1209:0002 (one WebUSB grant) and carry the serial (the MCU's unique ID), which pins
// the picked scope across hand-offs.
import { sleep, type Opener, type Pipe } from './update';

export const FREEHDS_USB = { vendorId: 0x1209, productId: 0x0002 };
export const SCOPE_USB = [FREEHDS_USB];
const enc = new TextEncoder();

export const usbAvailable = () => typeof navigator !== 'undefined' && 'usb' in navigator;

// The one scope this page may already use, else the browser's chooser (needs a user gesture: call it first).
// WebUSB's permission is its own, apart from Web Serial's, so the first update asks once per scope.
export async function pickScope(usb: USB = navigator.usb!) {
  const granted = (await usb.getDevices()).filter((d) => isScope(d));
  return granted.length === 1 ? granted[0] : usb.requestDevice({ filters: SCOPE_USB });
}

export const isScope = (d: USBDevice, serial?: string) =>
  SCOPE_USB.some((id) => d.vendorId === id.vendorId && d.productId === id.productId) &&
  (serial === undefined || d.serialNumber === serial);

// Opens the scope with SERIAL (the picked one: never another FreeHDS scope on the same computer) once it is there.
export function usbOpener(usb: USB, serial?: string): Opener {
  return async (waitMs) => {
    const end = Date.now() + waitMs;
    let last: unknown = new Error('no FreeHDS scope on USB');
    for (;;) {
      const dev = (await usb.getDevices()).find((d) => isScope(d, serial));
      if (dev) {
        try { return await openPipe(dev); } catch (e) { last = e; }
      }
      if (Date.now() >= end) throw last;
      await sleep(300);
    }
  };
}

async function openPipe(dev: USBDevice): Promise<Pipe> {
  if (!dev.opened) await dev.open();
  // Never set the configuration again when there is one: it resets the host's drivers on the other interfaces.
  if (!dev.configuration) await dev.selectConfiguration(1);
  const intf = dev.configuration!.interfaces.find((i) => i.alternate.interfaceClass === 0xff);
  if (!intf) throw new Error('the scope has no vendor interface');
  await dev.claimInterface(intf.interfaceNumber);
  const ep = (dir: 'in' | 'out') => intf.alternate.endpoints.find((e) => e.direction === dir && e.type === 'bulk')!.endpointNumber;
  const epIn = ep('in'), epOut = ep('out');
  const dec = new TextDecoder();
  let buf = '', closed = false;
  let waiter = null as (() => void) | null; // set by line(): `as` keeps TS from narrowing it to null in the loop

  void (async () => {
    try {
      while (!closed) {
        const r = await dev.transferIn(epIn, 512);
        if (r.data) buf += dec.decode(r.data, { stream: true });
        waiter?.();
      }
    } catch { /* closed, or the scope re-enumerated */ }
    closed = true;
    waiter?.();
  })();

  return {
    async write(line) {
      if (closed) throw new Error('USB link closed');
      await dev.transferOut(epOut, enc.encode(line + '\n'));
    },
    line(timeoutMs) {
      return new Promise((resolve, reject) => {
        const timer = setTimeout(() => { waiter = null; reject(new Error('no reply')); }, timeoutMs);
        waiter = () => {
          const i = buf.indexOf('\n');
          if (i >= 0) {
            const text = buf.slice(0, i).replace(/\r$/, '');
            buf = buf.slice(i + 1);
            clearTimeout(timer);
            waiter = null;
            resolve(text);
          } else if (closed) {
            clearTimeout(timer);
            waiter = null;
            reject(new Error('USB link closed'));
          }
        };
        waiter();
      });
    },
    drain() { buf = ''; },
    async close() {
      closed = true;
      try { await dev.releaseInterface(intf.interfaceNumber); } catch { /* gone */ }
      try { await dev.close(); } catch { /* gone */ }
    },
  };
}
