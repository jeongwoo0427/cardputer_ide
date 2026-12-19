// Copy the built web IDE (web/dist/*.gz) to the device's SD card (cpx/www)
// through the generic file API (PUT /fs/cpx/www/<file>).
//   node deploy.mjs [host]      host: default $CPX_HOST or cardputer.local
//   CPX_TOKEN is sent if set.
import { readdirSync, readFileSync } from 'node:fs';

const host = process.argv[2] || process.env.CPX_HOST || 'cardputer.local';
const headers = process.env.CPX_TOKEN ? { 'X-CPX-Token': process.env.CPX_TOKEN } : {};
// index.html last: until it lands, "/" keeps showing the Wi-Fi page
const files = readdirSync('dist').filter((f) => f.endsWith('.gz'))
  .sort((a, b) => (a.startsWith('index.') ? 1 : 0) - (b.startsWith('index.') ? 1 : 0));
for (const f of files) {
  const body = readFileSync(`dist/${f}`);
  const t0 = Date.now();
  const r = await fetch(`http://${host}/fs/cpx/www/${f}`, { method: 'PUT', body, headers });
  if (!r.ok) throw new Error(`${f}: ${r.status} ${await r.text()}`);
  console.log(`${f.padEnd(20)} ${String(body.length).padStart(7)} B  ${Date.now() - t0} ms`);
}
console.log(`open http://${host}/`);
