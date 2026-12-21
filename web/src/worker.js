// Compiler worker: loads the toolchain once, then compiles on request.
import { Compiler } from './compiler.js';

let compiler = null;
let loading = null;

async function load() {
  const t0 = performance.now();
  const r = await fetch('toolchain.bin', { cache: 'no-cache' });
  if (!r.ok) throw new Error(`toolchain.bin: HTTP ${r.status}`);
  compiler = new Compiler(new Uint8Array(await r.arrayBuffer()));
  await compiler.ready();
  return performance.now() - t0;
}

self.onmessage = async (e) => {
  const { id, type } = e.data;
  try {
    if (!loading) loading = load();
    const loadMs = await loading;
    if (type === 'init') {
      self.postMessage({ id, ok: true, loadMs });
    } else if (type === 'checkC') {
      self.postMessage({ id, ...(await compiler.checkC(e.data.name, e.data.text, e.data.headers, e.data.link)) });
    } else if (type === 'checkPy') {
      self.postMessage({ id, ...(await compiler.checkPy(e.data.name, e.data.text)) });
    } else if (type === 'sources') {
      // headers and Python stubs as text, for hover info and go to definition
      const files = {};
      for (const [p, d] of compiler.files) if (/\.(h|pyi)$/.test(p) || p.startsWith('/cide/pylib/')) files[p] = new TextDecoder().decode(d);
      self.postMessage({ id, files });
    } else if (type === 'compile') {
      const r = await compiler.compile(e.data.app, e.data.sources);
      self.postMessage({ id, ...r }, r.wasm ? [r.wasm.buffer] : []);
    }
  } catch (err) {
    loading = null;
    self.postMessage({ id, ok: false, fatal: String(err.message || err) });
  }
};
