// C -> WebAssembly for CardputerIDE apps, using xcc's compiler running on runWasi().
import { MemFS, runWasi } from './wasi.js';

// Functions the device provides to apps (firmware/components/pf_wasm/pf_wasm.c, pf_wasm_dev.c).
// Anything else the app calls is reported as an error before upload.
export const DEVICE_IMPORTS = {
  env: ['gpio_config', 'gpio_set_level', 'gpio_get_level', 'vTaskDelay', 'xTaskGetTickCount',
    'esp_timer_get_time', 'cide_reg_read', 'cide_reg_write', 'cide_abort_on_error',
    // device API (firmware/components/pf_wasm/pf_wasm_dev.c)
    'bsp_display_new', 'esp_lcd_panel_draw_bitmap', 'esp_lcd_panel_disp_on_off',
    'bsp_display_brightness_set', 'bsp_display_backlight_on', 'bsp_display_backlight_off',
    'bsp_display_fill_rect', 'bsp_display_text', 'ledc_timer_config', 'ledc_channel_config', 'ledc_set_duty',
    'ledc_update_duty', 'ledc_get_duty', 'ledc_set_freq', 'ledc_stop', 'adc_oneshot_new_unit',
    'adc_oneshot_config_channel', 'adc_oneshot_read', 'adc_oneshot_del_unit', 'adc_oneshot_io_to_channel',
    'adc_cali_create_scheme_curve_fitting', 'adc_cali_raw_to_voltage',
    'adc_cali_delete_scheme_curve_fitting', 'bsp_i2c_init', 'bsp_i2c_get_handle', 'i2c_new_master_bus',
    'i2c_del_master_bus', 'i2c_master_bus_add_device', 'i2c_master_bus_rm_device', 'i2c_master_transmit',
    'i2c_master_receive', 'i2c_master_transmit_receive', 'i2c_master_probe', 'bsp_keyboard_init',
    'bsp_keyboard_read', 'bsp_audio_codec_speaker_init', 'bsp_audio_codec_microphone_init', 'bsp_audio_volume',
    'esp_codec_dev_open', 'esp_codec_dev_set_out_vol', 'esp_codec_dev_set_in_gain', 'esp_codec_dev_write',
    'esp_codec_dev_read', 'esp_codec_dev_close', 'esp_codec_dev_delete', 'bsp_imu_init',
    // HTTP / HTTPS (pf_wasm_net.c)
    'esp_http_client_init', 'esp_http_client_set_url', 'esp_http_client_set_method',
    'esp_http_client_set_timeout_ms', 'esp_http_client_set_header', 'esp_http_client_set_post_field',
    'esp_http_client_perform', 'esp_http_client_open', 'esp_http_client_write',
    'esp_http_client_fetch_headers', 'esp_http_client_read', 'esp_http_client_read_response',
    'esp_http_client_get_status_code', 'esp_http_client_get_content_length',
    'esp_http_client_is_chunked_response', 'esp_http_client_set_redirection', 'esp_http_client_close',
    'esp_http_client_cleanup', 'esp_crt_bundle_attach',
    // parts (pf_wasm_parts.c)
    'led_strip_new_rmt_device', 'led_strip_set_pixel', 'led_strip_set_pixel_rgbw', 'led_strip_refresh',
    'led_strip_clear', 'led_strip_del', 'ir_send_nec', 'ir_send_raw', 'ir_receiver_start', 'ir_receive_nec',
    'ir_receive_raw', 'ir_receiver_stop',
    // synthesizer (pf_wasm_parts.c)
    'synth_open', 'synth_instrument', 'synth_set', 'synth_play', 'synth_play_file', 'synth_playing',
    'synth_wait', 'synth_note_on', 'synth_note_off', 'synth_stop'],
  wasi_snapshot_preview1: ['fd_write', 'fd_read', 'fd_seek', 'fd_close', 'fd_filestat_get',
    'fd_prestat_get', 'args_sizes_get', 'args_get', 'environ_sizes_get', 'environ_get',
    'clock_time_get', 'random_get', 'proc_exit',
    // files on /sdcard (pf_wasm_fs.c)
    'fd_prestat_dir_name', 'path_open', 'path_filestat_get', 'path_create_directory',
    'path_remove_directory', 'path_unlink_file', 'path_rename'],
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

// "file(line): warning: msg" / "file(line): msg", then the source line and a caret line
//   ("  ^~~~"): -> diagnostics with col / len when the caret is there.
//   file is the path given to the compiler; map(path) turns it into ours
export function parseDiagnostics(text, map) {
  const diags = [];
  const ls = text.split('\n');
  for (let i = 0; i < ls.length; i++) {
    const m = /^(.+?)\((\d+)\): (warning: )?(.*)$/.exec(ls[i]);
    if (!m) continue;
    const d = { file: map(m[1]), line: +m[2], severity: m[3] ? 'warning' : 'error', message: m[4] };
    const caret = /^(\s*)(\^~*)\s*$/.exec(ls[i + 2] || '');
    if (caret) { d.col = caret[1].length; d.len = caret[2].length; }
    diags.push(d);
  }
  return diags;
}

// xcc reports a missing ';' at the next token, often the start of the next line:
// put it at the end of the line that needs it.
function fixMissingSemicolon(d, text) {
  if (!/^`;' expected/.test(d.message) || d.col === undefined) return d;
  const lines = text.split('\n');
  const cur = lines[d.line - 1] || '';
  if (d.col > cur.length - cur.trimStart().length) return d;
  let p = d.line - 2;
  while (p >= 0 && !lines[p].trim()) p--;
  if (p < 0) return d;
  const prev = lines[p].replace(/\s+$/, '');
  return { ...d, line: p + 1, col: Math.max(0, prev.length - 1), len: 1 };
}

// imports the device does not provide -> "not available" errors at the first call
// The C library's file calls come in as WASI imports: name the C function instead.
const WASI_AS = { path_open: 'fopen', fd_prestat_dir_name: 'fopen', path_filestat_get: 'stat',
  path_unlink_file: 'remove', fd_readdir: 'opendir' };
function unsupportedCalls(wasm, sources) {
  const out = [];
  const seen = new Set();
  for (const imp of wasmImports(wasm)) {
    const allowed = DEVICE_IMPORTS[imp.module];
    if (allowed && allowed.includes(imp.name)) continue;
    const fn = imp.module === 'wasi_snapshot_preview1' && WASI_AS[imp.name] ? WASI_AS[imp.name] : imp.name;
    if (seen.has(fn)) continue;
    seen.add(fn);
    const call = new RegExp(`\\b${fn}\\s*\\(`);
    const proto = new RegExp(`^\\s*[A-Za-z_][\\w\\s\\*]*\\b${fn}\\s*\\([^)]*\\)\\s*;`);
    let where = null;
    for (const pass of [true, false]) {
      for (const [name, text] of Object.entries(sources)) {
        if (!name.endsWith('.c')) continue;
        const lines = text.split('\n');
        const i = lines.findIndex((l) => call.test(l) && (!pass || !proto.test(l)));
        if (i >= 0) {
          const col = lines[i].search(call);
          where = { file: name, line: i + 1, col, len: fn.length };
          break;
        }
      }
      if (where) break;
    }
    out.push({
      file: where ? where.file : '', line: where ? where.line : 0, col: where?.col, len: where?.len, severity: 'error',
      message: fn !== imp.name ? `'${fn}' (files) is not available on the device`
        : `'${imp.name}' is not available on the device` + (imp.module === 'env' ? '' : ` (${imp.module})`),
    });
  }
  return out;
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
    for (const [p, d] of this.files) if (!p.startsWith('/usr/bin/')) fs.files.set(p, d);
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
    diagnostics.push(...unsupportedCalls(wasm, sources));   // calls the device does not have
    const ok = !diagnostics.some((d) => d.severity === 'error');
    return { ok, wasm: ok ? wasm.slice() : null, diagnostics, log, ms: performance.now() - t0 };
  }

  // Live check of one C file as it is typed (nothing goes to the device).
  //   headers: { 'util.h': text } from the same app; link: the file is the whole app
  //   (has main, no other .c), so the calls the device lacks can be checked too.
  async checkC(name, text, headers = {}, link = false) {
    await this.ready();
    const fs = new MemFS();
    for (const [p, d] of this.files) if (!p.startsWith('/usr/bin/')) fs.files.set(p, d);
    const dir = '/src/live';
    for (const [h, t] of Object.entries(headers)) fs.write(`${dir}/${h}`, t);
    fs.write(`${dir}/${name}`, text);
    const args = link
      ? ['cc', '-I', '/cide/include', '-I', dir, '-Wl,--allow-undefined', '-o', '/out/live.wasm', `${dir}/${name}`]
      : ['cc', '-I', '/cide/include', '-I', dir, '-c', '-o', '/out/live.o', `${dir}/${name}`];
    const r = await runWasi(this.module, { args, fs });
    const map = (p) => (p.startsWith(dir + '/') ? p.slice(dir.length + 1) : p);
    let diagnostics = parseDiagnostics((r.stdout + r.stderr).trim(), map)
      .filter((d) => d.file === name).map((d) => fixMissingSemicolon(d, text));
    if (link && r.code === 0) {
      const wasm = fs.read('/out/live.wasm');
      if (wasm) diagnostics.push(...unsupportedCalls(wasm, { [name]: text }));
    }
    return { diagnostics };
  }

  // Python: the device's own MicroPython compiler (pycheck.wasm), compile only.
  async checkPy(name, text) {
    if (!this.pyModule) {
      const bin = this.files.get('/usr/bin/pycheck.wasm');
      if (!bin) return { diagnostics: [] };
      this.pyModule = await WebAssembly.compile(bin);
    }
    const fs = new MemFS();
    const path = `/src/${name}`;
    fs.write(path, text);
    const r = await runWasi(this.pyModule, { args: ['pycheck', path], fs });
    const diagnostics = [];
    for (const l of (r.stdout + r.stderr).split('\n')) {
      const m = /^(.*?):(\d+): (.*)$/.exec(l);
      if (m && m[1] === path) diagnostics.push({ file: name, line: Math.max(1, +m[2]), severity: 'error', message: m[3] });
    }
    return { diagnostics };
  }
}
