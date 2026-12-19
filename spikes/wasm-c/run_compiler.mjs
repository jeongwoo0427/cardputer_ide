// Run the WebAssembly build of the compiler under WASI (what a browser
// worker would do with an in-memory filesystem).
import { readFile } from 'node:fs/promises';
import { WASI } from 'node:wasi';
const t0 = performance.now();
const wasi = new WASI({
  version: 'preview1',
  args: ['cc', '-I', '/spike/sdk/include', '-Wl,--allow-undefined', '-o', '/spike/app/main2.wasm', '/spike/app/main.c'],
  preopens: { '/usr/include': '/tmp/spike/xcc/include', '/usr/lib': '/tmp/spike/xcc/lib', '/spike': '/tmp/spike', '/tmp': '/tmp/spike/tmpfs' },
});
const mod = await WebAssembly.compile(await readFile('/tmp/spike/xcc/cc.wasm'));
const inst = await WebAssembly.instantiate(mod, { wasi_snapshot_preview1: wasi.wasiImport });
const code = wasi.start(inst);
console.log('compiler exit', code, 'in', (performance.now() - t0).toFixed(0), 'ms');
