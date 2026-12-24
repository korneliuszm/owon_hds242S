// A .zip of FILES in FOLDER, stored without compression (PKWARE APPNOTE 4.3)
import { crc32 } from './fw/update';

export function zip(folder: string, files: { name: string; data: Uint8Array }[], when = new Date()): Uint8Array {
  const time = (when.getHours() << 11) | (when.getMinutes() << 5) | (when.getSeconds() >> 1);
  const date = ((when.getFullYear() - 1980) << 9) | ((when.getMonth() + 1) << 5) | when.getDate();
  const le = (...f: [number, 2 | 4][]) => f.flatMap(([v, n]) => Array.from({ length: n }, (_, i) => (v >>> (8 * i)) & 0xff));
  const parts: Uint8Array[] = [], central: number[] = [];
  let at = 0;
  for (const f of files) {
    const name = new TextEncoder().encode(`${folder}/${f.name}`), n = f.data.length;
    const common = le([20, 2], [0x800, 2], [0, 2], [time, 2], [date, 2], [crc32(f.data), 4], [n, 4], [n, 4], [name.length, 2], [0, 2]);
    parts.push(Uint8Array.from([...le([0x04034b50, 4]), ...common, ...name]), f.data);
    central.push(...le([0x02014b50, 4], [20, 2]), ...common, ...le([0, 2], [0, 2], [0, 2], [0, 4], [at, 4]), ...name);
    at += 30 + name.length + n;
  }
  parts.push(Uint8Array.from([...central, ...le([0x06054b50, 4], [0, 2], [0, 2], [files.length, 2], [files.length, 2], [central.length, 4], [at, 4], [0, 2])]));
  const out = new Uint8Array(parts.reduce((s, p) => s + p.length, 0));
  let o = 0;
  for (const p of parts) { out.set(p, o); o += p.length; }
  return out;
}
