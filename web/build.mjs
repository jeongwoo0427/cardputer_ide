// Build the web IDE into web/dist (what goes to the SD card as CardputerIDE/www).
//   node build.mjs [xcc dir]       (xcc dir: default ~/xcc, needs cc.wasm)
import { build } from 'esbuild';
import { execFileSync } from 'node:child_process';
import { copyFileSync, mkdirSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { gzipSync } from 'node:zlib';
import { homedir } from 'node:os';
import { join } from 'node:path';

const xcc = process.argv[2] || join(homedir(), 'xcc');
const dist = 'dist';
rmSync(dist, { recursive: true, force: true });
mkdirSync(dist);
const common = { bundle: true, minify: true, format: 'iife', target: ['es2020'], legalComments: 'none' };
await build({ ...common, entryPoints: ['src/app.js'], outfile: `${dist}/app.js` });
await build({ ...common, entryPoints: ['src/worker.js'], outfile: `${dist}/worker.js` });
copyFileSync('src/index.html', `${dist}/index.html`);
copyFileSync('src/style.css', `${dist}/style.css`);
execFileSync('node', ['tools/pack-toolchain.mjs', xcc, '../sdk/c/include', `${dist}/toolchain.bin`, 'assets/pycheck.wasm'], { stdio: 'inherit' });

// The device sends <file>.gz with Content-Encoding: gzip; only .gz goes to the SD card.
let total = 0;
for (const f of readdirSync(dist)) {
  const raw = readFileSync(join(dist, f));
  const gz = gzipSync(raw, { level: 9 });
  writeFileSync(join(dist, f + '.gz'), gz);
  rmSync(join(dist, f));
  total += gz.length;
  console.log(`${(f + '.gz').padEnd(20)} ${String(gz.length).padStart(8)} (${raw.length})`);
}
console.log(`total ${total} bytes`);
