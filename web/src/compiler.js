// C -> WebAssembly for CPX apps, using xcc's compiler running on runWasi().
import { MemFS, runWasi } from './wasi.js';

// Functions the device provides to apps (firmware/components/pf_wasm/pf_wasm.c).
// Anything else the app calls is reported as an error before upload.
export const DEVICE_IMPORTS = {
  env: ['gpio_config', 'gpio_set_level', 'gpio_get_level', 'vTaskDelay', 'xTaskGetTickCount',
    'esp_timer_get_time', 'cpx_reg_read', 'cpx_reg_write', 'cpx_abort_on_error'],
  wasi_snapshot_preview1: ['fd_write', 'fd_read', 'fd_seek', 'fd_close', 'fd_filestat_get',
    'fd_prestat_get', 'args_sizes_get', 'args_get', 'environ_sizes_get', 'environ_get',
    'clock_time_get', 'random_get', 'proc_exit'],
};

export function unpackToolchain(bytes) {
  const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const dec = new TextDecoder();
  if (dec.decode(bytes.subarray(0, 4)) !== 'CPXT') throw new Error('bad toolchain file');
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
export function parseDiagnostics(text, file) {
  const diags = [];
  const lines = text.split('\n');
  for (let k = 0; k < lines.length; k++) {
    const m = /^(.+?)\((\d+)\): (warning: )?(.*)$/.exec(lines[k]);
    if (m && m[1].endsWith(file)) {
      diags.push({ line: +m[2], severity: m[3] ? 'warning' : 'error', message: m[4] });
    }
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
  // -> { ok, wasm, diagnostics, log, ms }
  async compile(app, source) {
    await this.ready();
    const t0 = performance.now();
    const fs = new MemFS();
    for (const [p, d] of this.files) if (p !== '/usr/bin/cc.wasm') fs.files.set(p, d);
    const file = `/src/${app}/main.c`;
    fs.write(file, source);
    const out = `/out/${app}.wasm`;
    const args = ['cc', '-I', '/cpx/include', '-Wl,--allow-undefined', '-o', out, file];
    const r = await runWasi(this.module, { args, fs });
    const log = (r.stdout + r.stderr).trim();
    const diagnostics = parseDiagnostics(log, 'main.c');
    const wasm = fs.read(out);
    if (r.code !== 0 || !wasm) {
      if (!diagnostics.length) diagnostics.push({ line: 0, severity: 'error', message: log || `compiler exited with ${r.code}` });
      return { ok: false, diagnostics, log, ms: performance.now() - t0 };
    }
    // calls to functions the device does not have
    const lines = source.split('\n');
    for (const imp of wasmImports(wasm)) {
      const allowed = DEVICE_IMPORTS[imp.module];
      if (allowed && allowed.includes(imp.name)) continue;
      // the first call, not a prototype like "void foo(void);"
      const call = new RegExp(`\\b${imp.name}\\s*\\(`);
      const proto = new RegExp(`^\\s*[A-Za-z_][\\w\\s\\*]*\\b${imp.name}\\s*\\([^)]*\\)\\s*;`);
      let idx = lines.findIndex((l) => call.test(l) && !proto.test(l));
      if (idx < 0) idx = lines.findIndex((l) => call.test(l));
      const line = idx + 1;
      diagnostics.push({
        line, severity: 'error',
        message: `'${imp.name}' is not available on the device` +
          (imp.module === 'env' ? '' : ` (${imp.module})`),
      });
    }
    const ok = !diagnostics.some((d) => d.severity === 'error');
    return { ok, wasm: ok ? wasm.slice() : null, diagnostics, log, ms: performance.now() - t0 };
  }
}
