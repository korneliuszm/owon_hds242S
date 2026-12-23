// Writes release.json (tag, version, each file's name, size and SHA-256) for a FreeHDS release's files, which the
// Update and First install dialogs take (src/fw/release.ts). CI: `npm run release:files -- dist/release <tag>` after
// gh release download. Locally: `npm run release:files -- <folder with the release's files> <tag> public/release`.
import { createHash } from 'node:crypto';
import { copyFileSync, mkdirSync, readdirSync, readFileSync, unlinkSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { FPGA_NAME, parseRelease } from '../src/fw/release.ts';

const [from, tag, to = from] = process.argv.slice(2);
if (!from || !/^v\d/.test(tag ?? '')) {
  console.error('usage: release-files.mts <folder> <tag, e.g. v0.21.0> [into, default the folder]');
  process.exit(2);
}
const ours = (n: string) => n === 'app.bin' || n === 'install.bin' || FPGA_NAME.test(n);
const names = readdirSync(from).filter(ours).sort();
if (resolve(to) !== resolve(from)) {
  mkdirSync(to, { recursive: true });
  for (const n of readdirSync(to).filter(ours)) unlinkSync(join(to, n)); // an earlier release's files would linger
  for (const n of names) copyFileSync(join(from, n), join(to, n));
}
const files = names.map((name) => {
  const data = readFileSync(join(to, name));
  return { name, size: data.length, sha256: createHash('sha256').update(data).digest('hex') };
});
const release = parseRelease({ tag, version: tag.slice(1), files }); // what the page will refuse, refused here
if (!release.files.some((f) => f.name === 'app.bin')) throw new Error(`${from}: no app.bin`);
writeFileSync(join(to, 'release.json'), JSON.stringify(release, null, 2) + '\n');
for (const f of release.files) console.log(`${f.name} ${f.size} ${f.sha256}`);
console.log(`${join(to, 'release.json')}: ${release.tag}`);
