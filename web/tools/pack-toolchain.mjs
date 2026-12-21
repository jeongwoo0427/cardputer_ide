// Pack the browser compiler into one file:
//   cc.wasm (xcc's wcc, self-hosted) + libc headers/libs + the CardputerIDE SDK headers.
// Format: "CIDT" u32 count, then per entry: u16 path length, path (utf-8),
// u32 size, bytes. Paths are absolute in the compiler's in-memory filesystem.
//
//   node tools/pack-toolchain.mjs <xcc dir> <repo sdk/c/include> <out> [pycheck.wasm] [sdk/python]
// pycheck.wasm (tools/build-pycheck.sh) goes in as /usr/bin/pycheck.wasm; the Python
// module stubs (*.pyi, for hover info and go to definition) as /cide/python/, and the
// Python libraries (sdk/python/lib/*.py) as /cide/pylib/.
import { readFileSync, writeFileSync, readdirSync, statSync } from 'node:fs';
import { join, relative } from 'node:path';

const [xcc, sdk, out, pycheck, pystubs] = process.argv.slice(2);
if (!xcc || !sdk || !out) {
  console.error('usage: pack-toolchain.mjs <xcc dir> <sdk include dir> <out>');
  process.exit(1);
}
const entries = [];
const add = (path, file) => entries.push([path, readFileSync(file)]);

add('/usr/bin/cc.wasm', join(xcc, 'cc.wasm'));
if (pycheck) add('/usr/bin/pycheck.wasm', pycheck);
// headers and libs exactly as xcc's own web playground ships them
const list = JSON.parse(readFileSync(join(xcc, 'src/wcc/www/lib_list.json'), 'utf8'));
const walk = (node, prefix) => {
  for (const [k, v] of Object.entries(node)) {
    if (typeof v === 'string') {
      if (prefix + k !== '/usr/bin/cc') add(prefix + k, join(xcc, v));
    } else walk(v, prefix + k + '/');
  }
};
walk(list, '/');
// CardputerIDE SDK (ESP-IDF shaped headers)
const walkDir = (dir) => {
  for (const name of readdirSync(dir)) {
    const p = join(dir, name);
    if (statSync(p).isDirectory()) walkDir(p);
    else add('/cide/include/' + relative(sdk, p), p);
  }
};
walkDir(sdk);
if (pystubs) for (const name of readdirSync(pystubs)) if (name.endsWith('.pyi')) add('/cide/python/' + name, join(pystubs, name));
// Python libraries for parts (servo, sensors): the IDE adds the ones an app imports to its bundle
const pylib = pystubs && join(pystubs, 'lib');
if (pylib) for (const name of readdirSync(pylib)) if (name.endsWith('.py')) add('/cide/pylib/' + name, join(pylib, name));

const enc = new TextEncoder();
let size = 8;
for (const [p, d] of entries) size += 2 + enc.encode(p).length + 4 + d.length;
const buf = new Uint8Array(size), dv = new DataView(buf.buffer);
buf.set(enc.encode('CIDT'), 0);
dv.setUint32(4, entries.length, true);
let o = 8;
for (const [p, d] of entries) {
  const pb = enc.encode(p);
  dv.setUint16(o, pb.length, true); o += 2;
  buf.set(pb, o); o += pb.length;
  dv.setUint32(o, d.length, true); o += 4;
  buf.set(d, o); o += d.length;
}
writeFileSync(out, buf);
console.log(`${out}: ${entries.length} files, ${size} bytes`);
