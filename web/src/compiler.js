// C -> WebAssembly for CardputerIDE apps, using xcc's compiler running on runWasi().
import { MemFS, runWasi } from './wasi.js';

// Functions the device provides to apps (firmware/components/pf_wasm/pf_wasm.c).
// Anything else the app calls is reported as an error before upload.
export const DEVICE_IMPORTS = {
  env: ['gpio_config', 'gpio_set_level', 'gpio_get_level', 'vTaskDelay', 'xTaskGetTickCount',
    'esp_timer_get_time', 'cide_reg_read', 'cide_reg_write', 'cide_abort_on_error'],
  wasi_snapshot_preview1: ['fd_write', 'fd_read', 'fd_seek', 'fd_close', 'fd_filestat_get',
    'fd_prestat_get', 'args_sizes_get', 'args_get', 'environ_sizes_get', 'environ_get',
    'clock_time_get', 'random_get', 'proc_exit'],
};

export function unpackToolchain(bytes) {
  const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const dec = new TextDecoder();
  if (dec.decode(bytes.subarray(0, 4)) !== 'CIDT') throw new Error('bad toolchain file');
  const n = dv.getUint32(4, true);
  const files = new Map();
  let o = 8;
  for (let i = 0; i < n; i++) {
    const pl = dv.getUint16(o, true); o += 2;
    const path = dec.decode(bytes.subarray(o, o + pl)); o += pl;
    const size = dv.getUint32(o, true); o += 4;
    files.set(path, bytes.subarray(o, o + size)); o += size;
  }
  return files;
}

// Imports of a wasm binary: [{module, name}]
export function wasmImports(bytes) {
  const out = [];
  let i = 8;
  const leb = () => { let r = 0, s = 0, x; do { x = bytes[i++]; r |= (x & 0x7f) << s; s += 7; } while (x & 0x80); return r >>> 0; };
  const name = () => { const l = leb(); const s = new TextDecoder().decode(bytes.subarray(i, i + l)); i += l; return s; };
  while (i < bytes.length) {
    const id = bytes[i++]; const len = leb(); const end = i + len;
    if (id === 2) {
      const count = leb();
      for (let k = 0; k < count; k++) {
        const module = name(), field = name(), kind = bytes[i++];
        if (kind === 0) leb();                       // func: type index
        else if (kind === 1) { i++; const f = leb(); leb(); if (f & 1) leb(); }   // table
        else if (kind === 2) { const f = leb(); leb(); if (f & 1) leb(); }        // memory
        else if (kind === 3) { i += 2; }             // global: type, mut
        out.push({ module, name: field, kind });
      }
    }
    i = end;
  }
  return out;
}

// "file(line): warning: msg" / "file(line): msg" (+ caret lines) -> diagnostics
//   file is the path given to the compiler; map(path) turns it into ours
export function parseDiagnostics(text, map) {
  const diags = [];
  for (const l of text.split('\n')) {
    const m = /^(.+?)\((\d+)\): (warning: )?(.*)$/.exec(l);
    if (m) diags.push({ file: map(m[1]), line: +m[2], severity: m[3] ? 'warning' : 'error', message: m[4] });
  }
  return diags;
}

export class Compiler {
  constructor(toolchainBytes) {
    this.files = unpackToolchain(toolchainBytes);
    this.module = null;
  }
  async ready() {
    if (!this.module) this.module = await WebAssembly.compile(this.files.get('/usr/bin/cc.wasm'));
  }
  // sources: { 'main.c': text, 'util.c': text, 'util.h': text, ... }
  // -> { ok, wasm, diagnostics: [{file, line, severity, message}], log, ms }
  async compile(app, sources) {
    await this.ready();
    const t0 = performance.now();
    const fs = new MemFS();
    for (const [p, d] of this.files) if (p !== '/usr/bin/cc.wasm') fs.files.set(p, d);
    const dir = `/src/${app}`;
    const cfiles = [];
    for (const [name, text] of Object.entries(sources)) {
      fs.write(`${dir}/${name}`, text);
      if (name.endsWith('.c')) cfiles.push(`${dir}/${name}`);
    }
    const map = (p) => (p.startsWith(dir + '/') ? p.slice(dir.length + 1) : p);
    if (!cfiles.length) {
      return { ok: false, diagnostics: [{ file: '', line: 0, severity: 'error', message: 'no .c files in this app' }], log: '', ms: 0 };
    }
    const out = `/out/${app}.wasm`;
    const args = ['cc', '-I', '/cide/include', '-I', dir, '-Wl,--allow-undefined', '-o', out, ...cfiles.sort()];
    const r = await runWasi(this.module, { args, fs });
    const log = (r.stdout + r.stderr).trim();
    const diagnostics = parseDiagnostics(log, map);
    const wasm = fs.read(out);
    if (r.code !== 0 || !wasm) {
      if (!diagnostics.some((d) => d.severity === 'error')) {
        diagnostics.push({ file: '', line: 0, severity: 'error', message: log || `compiler exited with ${r.code}` });
      }
      return { ok: false, diagnostics, log, ms: performance.now() - t0 };
    }
    // calls to functions the device does not have: point at the first call
    for (const imp of wasmImports(wasm)) {
      const allowed = DEVICE_IMPORTS[imp.module];
      if (allowed && allowed.includes(imp.name)) continue;
      const call = new RegExp(`\\b${imp.name}\\s*\\(`);
      const proto = new RegExp(`^\\s*[A-Za-z_][\\w\\s\\*]*\\b${imp.name}\\s*\\([^)]*\\)\\s*;`);
      let where = null;
      for (const pass of [true, false]) {
        for (const [name, text] of Object.entries(sources)) {
          if (!name.endsWith('.c')) continue;
          const lines = text.split('\n');
          const i = lines.findIndex((l) => call.test(l) && (!pass || !proto.test(l)));
          if (i >= 0) { where = { file: name, line: i + 1 }; break; }
        }
        if (where) break;
      }
      diagnostics.push({
        file: where ? where.file : '', line: where ? where.line : 0, severity: 'error',
        message: `'${imp.name}' is not available on the device` + (imp.module === 'env' ? '' : ` (${imp.module})`),
      });
    }
    const ok = !diagnostics.some((d) => d.severity === 'error');
    return { ok, wasm: ok ? wasm.slice() : null, diagnostics, log, ms: performance.now() - t0 };
  }
}
