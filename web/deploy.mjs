// Copy the built web IDE (web/dist/*.gz) to the device's SD card (CardputerIDE/www)
// through the generic file API (PUT /fs/CardputerIDE/www/<file>).
//   node deploy.mjs [host]      host: default $CIDE_HOST or cardputer-ide.local
//   CIDE_TOKEN is sent if set.
import { readdirSync, readFileSync } from 'node:fs';

const host = process.argv[2] || process.env.CIDE_HOST || 'cardputer-ide.local';
const headers = process.env.CIDE_TOKEN ? { 'X-CIDE-Token': process.env.CIDE_TOKEN } : {};
// index.html last: until it lands, "/" keeps showing the Wi-Fi page
const files = readdirSync('dist').filter((f) => f.endsWith('.gz'))
  .sort((a, b) => (a.startsWith('index.') ? 1 : 0) - (b.startsWith('index.') ? 1 : 0));
for (const f of files) {
  const body = readFileSync(`dist/${f}`);
  const t0 = Date.now();
  const r = await fetch(`http://${host}/fs/CardputerIDE/www/${f}`, { method: 'PUT', body, headers });
  if (!r.ok) throw new Error(`${f}: ${r.status} ${await r.text()}`);
  console.log(`${f.padEnd(20)} ${String(body.length).padStart(7)} B  ${Date.now() - t0} ms`);
}
console.log(`open http://${host}/`);
