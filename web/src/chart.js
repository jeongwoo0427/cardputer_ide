/*
 * CSV charts (the Logger's files): one chart per column, stacked, with a shared x axis.
 *   hover      the values at that point in every chart
 *   drag       zoom into that span; double-click: all of it
 *   chips      show or hide a column
 * x axis: the t_s column (seconds) when there is one, else the row number.
 */

export function parseCsv(text) {
  const lines = text.replace(/\r/g, '').split('\n').filter((l) => l.trim());
  if (!lines.length) return { cols: [], rows: 0 };
  const head = lines[0].split(',').map((s) => s.trim());
  const data = head.map(() => []);
  for (let i = 1; i < lines.length; i++) {
    const cells = lines[i].split(',');
    for (let c = 0; c < head.length; c++) {
      const s = (cells[c] ?? '').trim();
      data[c].push(s === '' ? NaN : Number(s));
    }
  }
  const raw = head.map((_, c) => lines.slice(1).map((l) => (l.split(',')[c] ?? '').trim()));
  const cols = head.map((name, c) => ({
    name,
    values: data[c],
    text: raw[c],
    numeric: data[c].some((v) => !Number.isNaN(v)) && data[c].every((v, i) => !Number.isNaN(v) || raw[c][i] === ''),
  }));
  return { cols, rows: lines.length - 1 };
}

// "battery_V" -> {label: "battery", unit: "V"}; known unit suffixes only
const UNITS = { V: 'V', pct: '%', C: '°C', g: 'g', dps: '°/s', dBFS: 'dBFS', dBm: 'dBm', hPa: 'hPa', s: 's' };
function labelOf(name) {
  const m = /^(.*)_([A-Za-z]+)$/.exec(name);
  if (m && UNITS[m[2]]) return { label: m[1].replace(/_/g, ' '), unit: UNITS[m[2]] };
  return { label: name.replace(/_/g, ' '), unit: '' };
}

const fmt = (v) => (Number.isNaN(v) || v === undefined ? '–' : Math.abs(v) >= 1000 || Number.isInteger(v) ? String(Math.round(v * 100) / 100) : v.toPrecision(4).replace(/\.?0+$/, ''));
function fmtTime(s) {
  if (!Number.isFinite(s)) return '';
  const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60), sec = s % 60;
  const ss = sec < 10 ? '0' + sec.toFixed(sec % 1 ? 1 : 0) : sec.toFixed(sec % 1 ? 1 : 0);
  return h ? `${h}:${String(m).padStart(2, '0')}:${ss}` : `${m}:${ss}`;
}

const PALETTE = ['#4e9ff5', '#e8a33d', '#5fc77a', '#e86f9c', '#a98cf0', '#3fc1c9', '#d9d05b', '#f07a55'];

export function renderCsvChart(root, text, { name, buttons = [] } = {}) {
  root.innerHTML = '';
  root.classList.add('chart');
  const { cols, rows } = parseCsv(text);
  const xi = cols.findIndex((c) => c.name === 't_s');
  const clock = cols.find((c) => c.name === 'time');
  const series = cols.filter((c, i) => c.numeric && i !== xi && c.name !== 'time');
  const X = xi >= 0 ? cols[xi].values : Array.from({ length: rows }, (_, i) => i);
  const xName = xi >= 0 ? 'time' : 'row';

  const head = document.createElement('div');
  head.className = 'ch-head';
  const title = document.createElement('div');
  title.innerHTML = `<b></b> <span class="dim"></span>`;
  title.firstChild.textContent = name || 'CSV';
  title.lastChild.textContent = `${rows} rows · ${series.length} columns` + (xi >= 0 && rows ? ` · ${fmtTime(X[X.length - 1] - X[0])}` : '');
  const btns = document.createElement('div');
  btns.className = 'ch-btns';
  for (const [label, fn] of buttons) {
    const b = document.createElement('button');
    b.textContent = label;
    b.onclick = fn;
    btns.append(b);
  }
  const png = document.createElement('button');
  png.textContent = 'Save PNG';
  btns.append(png);
  head.append(title, btns);
  root.append(head);
  if (!series.length) {
    const p = document.createElement('p');
    p.textContent = 'No numeric columns to chart. Open it as text instead.';
    root.append(p);
    return;
  }

  const chips = document.createElement('div');
  chips.className = 'ch-chips';
  const shown = new Set(series.slice(0, 6).map((s) => s.name));
  const color = new Map(series.map((s, i) => [s.name, PALETTE[i % PALETTE.length]]));
  for (const s of series) {
    const c = document.createElement('button');
    c.className = 'ch-chip';
    c.textContent = labelOf(s.name).label + (labelOf(s.name).unit ? ` (${labelOf(s.name).unit})` : '');
    c.style.setProperty('--c', color.get(s.name));
    const sync = () => c.classList.toggle('on', shown.has(s.name));
    sync();
    c.onclick = () => { shown.has(s.name) ? shown.delete(s.name) : shown.add(s.name); sync(); layout(); };
    chips.append(c);
  }
  root.append(chips);
  const stack = document.createElement('div');
  stack.className = 'ch-stack';
  root.append(stack);
  const tip = document.createElement('div');
  tip.className = 'ch-tip';
  tip.hidden = true;
  root.append(tip);

  let x0 = X[0], x1 = X[X.length - 1];
  if (!(x1 > x0)) x1 = x0 + 1;
  let charts = [], hoverX = null, drag = null;
  const PAD_L = 64, PAD_R = 12, H = 120;

  function layout() {
    stack.innerHTML = '';
    charts = series.filter((s) => shown.has(s.name)).map((s) => {
      const box = document.createElement('div');
      box.className = 'ch-box';
      const lab = document.createElement('div');
      lab.className = 'ch-label';
      const cv = document.createElement('canvas');
      box.append(lab, cv);
      stack.append(box);
      return { s, cv, lab };
    });
    if (charts.length) charts[charts.length - 1].last = true;
    draw();
  }

  function range(s) {
    let lo = Infinity, hi = -Infinity, sum = 0, n = 0, last = NaN;
    for (let i = 0; i < X.length; i++) {
      if (X[i] < x0 || X[i] > x1) continue;
      const v = s.values[i];
      if (Number.isNaN(v)) continue;
      lo = Math.min(lo, v); hi = Math.max(hi, v); sum += v; n++; last = v;
    }
    return { lo, hi, avg: n ? sum / n : NaN, last, n };
  }

  function draw() {
    const dpr = window.devicePixelRatio || 1;
    const css = getComputedStyle(root);
    const fg = css.getPropertyValue('--fg').trim() || '#ccc', dim = css.getPropertyValue('--dim').trim() || '#888';
    const grid = css.getPropertyValue('--border').trim() || '#333';
    for (const ch of charts) {
      const { s, cv, lab } = ch;
      const w = Math.max(200, stack.clientWidth - 2), h = H + (ch.last ? 18 : 0);
      cv.width = w * dpr; cv.height = h * dpr;
      cv.style.width = w + 'px'; cv.style.height = h + 'px';
      const g = cv.getContext('2d');
      g.scale(dpr, dpr);
      g.clearRect(0, 0, w, h);
      const st = range(s);
      const { label, unit } = labelOf(s.name);
      lab.textContent = `${label}${unit ? ' (' + unit + ')' : ''}   min ${fmt(st.lo)} · avg ${fmt(st.avg)} · max ${fmt(st.hi)} · last ${fmt(st.last)}`;
      let lo = st.lo, hi = st.hi;
      if (!(hi >= lo)) { lo = 0; hi = 1; }
      if (hi - lo < 1e-9) { const m = Math.abs(lo) * 0.05 + 0.5; lo -= m; hi += m; }
      const padY = (hi - lo) * 0.08; lo -= padY; hi += padY;
      const pw = w - PAD_L - PAD_R, top = 6, ph = H - 12;
      const sx = (x) => PAD_L + ((x - x0) / (x1 - x0)) * pw;
      const sy = (v) => top + ph - ((v - lo) / (hi - lo)) * ph;
      // grid and y labels
      g.font = '11px ui-monospace, monospace';
      g.fillStyle = dim; g.strokeStyle = grid; g.lineWidth = 1;
      for (let k = 0; k <= 3; k++) {
        const v = lo + ((hi - lo) * k) / 3, y = Math.round(sy(v)) + 0.5;
        g.beginPath(); g.moveTo(PAD_L, y); g.lineTo(w - PAD_R, y); g.stroke();
        g.textAlign = 'right'; g.textBaseline = 'middle';
        g.fillText(fmt(v), PAD_L - 6, y);
      }
      if (ch.last) {                         // x labels under the last chart
        g.textAlign = 'center'; g.textBaseline = 'top';
        for (let k = 0; k <= 4; k++) {
          const x = x0 + ((x1 - x0) * k) / 4;
          g.fillText(xi >= 0 ? fmtTime(x) : String(Math.round(x)), sx(x), H + 2);
        }
      }
      // the line: min / max per pixel column, so long logs stay fast and keep their peaks
      g.strokeStyle = color.get(s.name); g.lineWidth = 1.5; g.beginPath();
      let pen = false, col = -1, cmin = 0, cmax = 0, cfirst = 0, clast = 0;
      const flush = () => {
        if (col < 0) return;
        const x = PAD_L + col + 0.5;
        if (!pen) { g.moveTo(x, sy(cfirst)); pen = true; } else g.lineTo(x, sy(cfirst));
        if (cmax !== cmin) { g.lineTo(x, sy(cmin)); g.lineTo(x, sy(cmax)); }
        g.lineTo(x, sy(clast));
      };
      for (let i = 0; i < X.length; i++) {
        if (X[i] < x0 || X[i] > x1) continue;
        const v = s.values[i];
        if (Number.isNaN(v)) { flush(); col = -1; pen = false; continue; }   // a gap: no line across
        const c = Math.floor(sx(X[i]) - PAD_L);
        if (c !== col) { flush(); col = c; cmin = cmax = cfirst = clast = v; }
        else { cmin = Math.min(cmin, v); cmax = Math.max(cmax, v); clast = v; }
      }
      flush();
      g.stroke();
      // hover line, drag span
      if (drag && drag.a !== drag.b) {
        g.fillStyle = 'rgba(78,159,245,0.15)';
        g.fillRect(Math.min(drag.a, drag.b), top, Math.abs(drag.b - drag.a), ph);
      }
      if (hoverX !== null) {
        g.strokeStyle = fg; g.globalAlpha = 0.4; g.lineWidth = 1;
        g.beginPath(); g.moveTo(Math.round(hoverX) + 0.5, top); g.lineTo(Math.round(hoverX) + 0.5, top + ph); g.stroke();
        g.globalAlpha = 1;
      }
      ch.sx = sx; ch.pw = pw;
    }
  }

  const xAt = (px) => x0 + ((px - PAD_L) / (charts[0]?.pw || 1)) * (x1 - x0);
  function nearest(x) {                       // the row closest to x
    let lo = 0, hi = X.length - 1;
    while (hi - lo > 1) { const m = (lo + hi) >> 1; if (X[m] < x) lo = m; else hi = m; }
    return Math.abs(X[lo] - x) <= Math.abs(X[hi] - x) ? lo : hi;
  }
  stack.addEventListener('mousemove', (e) => {
    const r = stack.getBoundingClientRect(), px = e.clientX - r.left;
    if (!charts.length || px < PAD_L) { hoverX = null; tip.hidden = true; draw(); return; }
    hoverX = px;
    if (drag) drag.b = px;
    const i = nearest(xAt(px));
    tip.innerHTML = '';
    const t = document.createElement('div');
    t.className = 'dim';
    t.textContent = (xi >= 0 ? fmtTime(X[i]) : 'row ' + X[i]) + (clock && clock.text[i] ? '  ·  ' + clock.text[i] : '');
    tip.append(t);
    for (const { s } of charts) {
      const d = document.createElement('div');
      const { label, unit } = labelOf(s.name);
      d.innerHTML = '<i></i> ';
      d.firstChild.style.background = color.get(s.name);
      d.append(`${label}: ${fmt(s.values[i])}${unit && !Number.isNaN(s.values[i]) ? ' ' + unit : ''}`);
      tip.append(d);
    }
    tip.hidden = false;
    const rr = root.getBoundingClientRect();
    tip.style.left = Math.min(e.clientX - rr.left + 14, rr.width - 200) + 'px';
    tip.style.top = (e.clientY - rr.top + root.scrollTop + 12) + 'px';
    draw();
  });
  stack.addEventListener('mouseleave', () => { hoverX = null; tip.hidden = true; if (drag) drag = null; draw(); });
  stack.addEventListener('mousedown', (e) => {
    const r = stack.getBoundingClientRect(), px = e.clientX - r.left;
    if (px >= PAD_L) { drag = { a: px, b: px }; e.preventDefault(); }
  });
  window.addEventListener('mouseup', () => {
    if (!drag) return;
    const a = Math.min(drag.a, drag.b), b = Math.max(drag.a, drag.b);
    drag = null;
    if (b - a > 6) { const na = xAt(a), nb = xAt(b); x0 = na; x1 = nb; }
    draw();
  });
  stack.addEventListener('dblclick', () => { x0 = X[0]; x1 = X[X.length - 1]; if (!(x1 > x0)) x1 = x0 + 1; draw(); });
  png.onclick = () => {
    if (!charts.length) return;
    const w = charts[0].cv.width, h = charts.reduce((n, c) => n + c.cv.height, 0);
    const out = document.createElement('canvas');
    out.width = w; out.height = h;
    const g = out.getContext('2d');
    g.fillStyle = getComputedStyle(root).backgroundColor || '#1e1e1e';
    g.fillRect(0, 0, w, h);
    let y = 0;
    for (const c of charts) { g.drawImage(c.cv, 0, y); y += c.cv.height; }
    out.toBlob((b) => {
      const a = document.createElement('a');
      a.href = URL.createObjectURL(b);
      a.download = (name || 'chart').replace(/\.csv$/i, '') + '.png';
      a.click();
      setTimeout(() => URL.revokeObjectURL(a.href), 1000);
    });
  };
  new ResizeObserver(() => draw()).observe(stack);
  layout();
}
