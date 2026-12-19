// WebUSB transport to a CMSIS-DAP v2 probe: its vendor-class bulk interface named "CMSIS-DAP" (the Raspberry Pi
// debugprobe, 2E8A:000C, or any probe that names its interface so). WebUSB can't filter by name: checked after opening.
import type { Transport } from './dap';

export const PI_PROBE = { vendorId: 0x2e8a, productId: 0x000c };
const FILTERS: USBDeviceFilter[] = [PI_PROBE, { classCode: 0xff }];

const isPiProbe = (d: USBDevice) => d.vendorId === PI_PROBE.vendorId && d.productId === PI_PROBE.productId;

// The probe this page may already use, else the browser's chooser (call it first: it needs the user's click)
export async function pickProbe(usb: USB = navigator.usb!) {
  const granted = (await usb.getDevices()).filter(isPiProbe);
  return granted.length === 1 ? granted[0] : usb.requestDevice({ filters: FILTERS });
}

function dapInterface(dev: USBDevice) {
  return dev.configuration?.interfaces.find((i) => {
    const a = i.alternate;
    const bulk = (dir: 'in' | 'out') => a.endpoints.some((e) => e.direction === dir && e.type === 'bulk');
    return a.interfaceClass === 0xff && bulk('in') && bulk('out') && (a.interfaceName?.includes('CMSIS-DAP') ?? isPiProbe(dev));
  });
}

// Opens DEV's CMSIS-DAP v2 interface; refuses a device without one
export async function openProbe(dev: USBDevice): Promise<{ transport: Transport; name: string }> {
  if (!dev.opened) await dev.open();
  if (!dev.configuration) await dev.selectConfiguration(1);
  const intf = dapInterface(dev);
  if (!intf) {
    await dev.close().catch(() => {});
    throw new Error(`${dev.productName ?? 'this device'} has no CMSIS-DAP v2 interface: pick the debug probe`);
  }
  await dev.claimInterface(intf.interfaceNumber);
  // The first bulk IN carries the replies (a second one, if any, is SWO)
  const ep = (dir: 'in' | 'out') => intf.alternate.endpoints.find((e) => e.direction === dir && e.type === 'bulk')!.endpointNumber;
  const epIn = ep('in'), epOut = ep('out');
  const transport: Transport = {
    async write(packet) {
      const r = await dev.transferOut(epOut, packet as Uint8Array<ArrayBuffer>);
      if (r.status !== 'ok') throw new Error(`USB write: ${r.status}`);
    },
    async read(max) {
      const r = await dev.transferIn(epIn, max);
      if (r.status !== 'ok' || !r.data) throw new Error(`USB read: ${r.status}`);
      return new Uint8Array(r.data.buffer, r.data.byteOffset, r.data.byteLength);
    },
    async close() {
      try { await dev.releaseInterface(intf.interfaceNumber); } catch { /* gone */ }
      try { await dev.close(); } catch { /* gone */ }
    },
  };
  return { transport, name: [dev.manufacturerName, dev.productName].filter(Boolean).join(' ') || 'CMSIS-DAP probe' };
}
