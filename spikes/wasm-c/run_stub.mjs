import { readFile } from 'node:fs/promises';
import { WASI } from 'node:wasi';
const wasi = new WASI({ version: 'preview1', args: ['blink', 'x'], env: {} });
let mem; const regs = {}; const log = [];
const u8 = () => new Uint8Array(mem.buffer); const dv = () => new DataView(mem.buffer);
const env = {
  gpio_config: (p) => { log.push(`gpio_config mask=${dv().getBigUint64(p, true)} mode=${dv().getInt32(p + 8, true)}`); return 0; },
  gpio_set_level: (g, l) => { log.push(`gpio ${g}=${l}`); return 0; },
  vTaskDelay: (t) => log.push(`delay ${t}`),
  cide_reg_write: (a, v) => { regs[a >>> 0] = v >>> 0; log.push(`REG_WRITE 0x${(a>>>0).toString(16)}=0x${(v>>>0).toString(16)}`); },
  cide_reg_read: (a) => regs[a >>> 0] ?? 0,
  i2c_new_master_bus: (cfg, out) => { log.push(`i2c bus sda=${dv().getInt32(cfg+4,true)} scl=${dv().getInt32(cfg+8,true)}`); dv().setInt32(out, 1, true); return 0; },
  i2c_master_bus_add_device: (b, cfg, out) => { log.push(`i2c add addr=0x${dv().getUint16(cfg+4,true).toString(16)} hz=${dv().getUint32(cfg+8,true)}`); dv().setInt32(out, 2, true); return 0; },
  i2c_master_transmit_receive: (d, w, wl, r, rl, t) => { log.push(`i2c xfer w[0]=0x${u8()[w].toString(16)} wl=${wl} rl=${rl} to=${t}`); u8()[r] = 0x23; return 0; },
  i2c_del_master_bus: () => 0,
  cide_abort_on_error: (e, f, l) => { throw new Error('abort ' + e); },
};
const { instance } = await WebAssembly.instantiate(await readFile('app/main.wasm'), { env, wasi_snapshot_preview1: wasi.wasiImport });
mem = instance.exports.memory;
let code; try { code = wasi.start(instance); } catch (e) { code = e; }
console.log(log.join('\n')); console.log('exit', code);
