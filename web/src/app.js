// CardputerIDE web IDE (VS Code style).
// Everything goes through the device's generic API (/fs, /apps, /run, /log,
// /stop, /info, /auth), so IDE features can grow without new firmware.
//   apps:    any folder with an app.json (name, id, start file); new ones go to /CardputerIDE/src
//   builds:  /CardputerIDE/apps/<id>.wasm | .py, <id>.json (the name), <id>.icon
import { EditorState, Compartment } from '@codemirror/state';
import { EditorView, hoverTooltip, keymap, lineNumbers, highlightActiveLine, highlightActiveLineGutter, drawSelection } from '@codemirror/view';
import { defaultKeymap, history, historyKeymap, indentWithTab, toggleComment, deleteTrailingWhitespace, undo } from '@codemirror/commands';
import { bracketMatching, indentOnInput, syntaxHighlighting, defaultHighlightStyle, foldGutter, indentRange, indentUnit, foldAll, unfoldAll, ensureSyntaxTree } from '@codemirror/language';
import { closeBrackets, closeBracketsKeymap, autocompletion } from '@codemirror/autocomplete';
import { searchKeymap, highlightSelectionMatches, openSearchPanel } from '@codemirror/search';
import { setDiagnostics, lintGutter } from '@codemirror/lint';
import { cpp } from '@codemirror/lang-cpp';
import { python } from '@codemirror/lang-python';
import { oneDark } from '@codemirror/theme-one-dark';
import { vim, Vim, getCM } from '@replit/codemirror-vim';
import { Keymap, formatKey, portable, normalize, eventKey, setLeader, WHEN_LABEL } from './keys.js';
import { TEMPLATES, PY_TEMPLATES } from './templates.js';
import { bundlePython } from './pybundle.js';
import { PY_MODULES } from './pymodules.js';
import { TUTORIALS } from './tutorials.gen.js';
import { scanC, scanPy, cleanComment } from './symbols.js';
import { renderCsvChart } from './chart.js';

const $ = (id) => document.getElementById(id);
const el = (tag, cls, text) => { const e = document.createElement(tag); if (cls) e.className = cls; if (text != null) e.textContent = text; return e; };
const NAME_RE = /^[A-Za-z0-9_-]{1,32}$/;
const SRC = '/CardputerIDE/src', APPS = '/CardputerIDE/apps';
const SETTINGS_PATH = '/CardputerIDE/ide/settings.json';
// Read-only paths come from settings.json "readOnly" (platform files by default). They are shown
// dimmed at the bottom of their folder, and changing them needs one extra confirmation.
const roList = () => (Array.isArray(settings.readOnly) ? settings.readOnly : DEFAULT_SETTINGS.readOnly)
  .map((x) => '/' + String(x).trim().replace(/^\/+|\/+$/g, '')).filter((x) => x.length > 1);
const isSystem = (p) => roList().some((s) => p === s || p.startsWith(s + '/'));
// Renaming/deleting/moving these would also take read-only files with them.
const holdsSystem = (p) => p === '/' || roList().some((s) => s.startsWith(p + '/'));
const locked = (p) => isSystem(p) || holdsSystem(p);
// true = go ahead
async function guardRO(p, what) {
  if (!locked(p)) return true;
  return confirmDlg('Read-only file', `${p} ${isSystem(p) ? 'is' : 'contains'} a read-only CardputerIDE file ` +
    `(listed in ${SETTINGS_PATH.slice(1)} → "readOnly").\n\n${what} it anyway? The Cardputer or this IDE may stop working.`, `${what} anyway`);
}
const isMac = /Mac|iPhone|iPad/.test(navigator.platform);
const MOD = isMac ? '⌘' : 'Ctrl+';

/* ================= device API ================= */

const encPath = (p) => p.split('/').map(encodeURIComponent).join('/');
const fsUrl = (p, q = '') => '/fs' + (p === '/' ? '' : encPath(p)) + q;
let loginWaiter = null;

async function api(url, opts = {}) {
  for (let attempt = 0; attempt < 2; attempt++) {
    const r = await fetch(url, { cache: 'no-store', credentials: 'same-origin', ...opts });
    if (r.status === 401 && attempt === 0 && !url.startsWith('/auth')) {
      await requireLogin();
      continue;
    }
    if (!r.ok && !opts.raw) {
      const text = await r.text().catch(() => '');
      throw new Error(`${opts.method || 'GET'} ${decodeURIComponent(url)}: ${r.status} ${text.trim()}`);
    }
    return r;
  }
}
const apiJson = async (u, o) => (await api(u, o)).json();
const fsList = (p) => apiJson(fsUrl(p));
const fsRead = async (p) => (await api(fsUrl(p))).text();
const fsWrite = (p, body) => api(fsUrl(p), { method: 'PUT', body });
const fsMkdir = (p) => api(fsUrl(p, '?mkdir=1'), { method: 'PUT' });
const fsDelete = (p, recursive) => api(fsUrl(p, recursive ? '?recursive=1' : ''), { method: 'DELETE' });
const fsMove = (p, to) => api(fsUrl(p, '?to=' + encodeURIComponent(to.replace(/^\//, ''))), { method: 'POST' });
const parentOf = (p) => p.slice(0, p.lastIndexOf('/')) || '/';
const baseName = (p) => p.slice(p.lastIndexOf('/') + 1);
const join = (dir, name) => (dir === '/' ? '' : dir) + '/' + name;

/* ================= login ================= */

function requireLogin() {
  if (!loginWaiter) {
    loginWaiter = new Promise((resolve) => {
      $('login').hidden = false;
      $('loginerr').textContent = '';
      $('loginpw').value = '';
      setTimeout(() => $('loginpw').focus(), 50);
      $('loginform').onsubmit = async (e) => {
        e.preventDefault();
        const r = await fetch('/auth/login', { method: 'POST', body: $('loginpw').value, credentials: 'same-origin' });
        if (r.ok) {
          $('login').hidden = true;
          loginWaiter = null;
          resolve();
        } else {
          $('loginerr').textContent = 'Wrong password';
          $('loginpw').select();
        }
      };
    });
  }
  return loginWaiter;
}

/* ================= output / panel ================= */

function out(text, cls, target = 'p-output') {
  const box = $(target);
  const atBottom = box.scrollTop + box.clientHeight >= box.scrollHeight - 10;
  box.appendChild(el('span', cls, text));
  while (box.childNodes.length > 3000) box.removeChild(box.firstChild);
  if (atBottom) box.scrollTop = box.scrollHeight;
}
const line = (t, cls) => out(t + '\n', cls);
let activePanel = 'output';
function showPanel(name) {
  togglePanel(true);
  for (const b of document.querySelectorAll('#ptabs button[data-p]')) b.classList.toggle('active', b.dataset.p === name);
  for (const p of ['output', 'problems', 'devlog', 'python', 'screen']) $('p-' + p).hidden = p !== name;
  activePanel = name;
  if (window.screenView) window.screenView.update();
  if (name === 'python' && window.pyRepl) window.pyRepl.show();
}
for (const b of document.querySelectorAll('#ptabs button[data-p]')) b.onclick = () => showPanel(b.dataset.p);
$('clear').onclick = () => {
  if (activePanel === 'python') $('py-out').textContent = '';
  else if (activePanel !== 'problems' && activePanel !== 'screen') $('p-' + activePanel).textContent = '';
};
$('hidepanel').onclick = () => togglePanel(false);
function togglePanel(show = $('panel').hidden) { $('panel').hidden = !show; $('psash').hidden = !show; if (window.screenView) window.screenView.update(); }

/* ================= Screen view: the Cardputer's screen, live, and keys to it ================= */

const screenView = (() => {
  const W = 240, H = 135;
  const cv = $('scr-canvas'), ctx = cv.getContext('2d');
  const img = ctx.createImageData(W, H);
  let seq = 0, running = false, paused = false, gotFrame = false, lastErr = '';
  const state = (t) => { $('scr-state').textContent = t; };
  const ZOOM_KEY = 'cide.screenZoom';
  let zoom = +(localStorage.getItem(ZOOM_KEY) || 0);
  $('scr-zoom').value = String(zoom);

  function layout() {
    let z = zoom;
    if (!z) {
      const r = $('scr-wrap').getBoundingClientRect();
      z = Math.max(1, Math.min(Math.floor((r.width - 8) / W), Math.floor((r.height - 8) / H)));
    }
    cv.style.width = W * z + 'px';
    cv.style.height = H * z + 'px';
  }
  new ResizeObserver(() => { if (!$('p-screen').hidden) layout(); }).observe($('scr-wrap'));
  $('scr-zoom').onchange = () => { zoom = +$('scr-zoom').value; try { localStorage.setItem(ZOOM_KEY, zoom); } catch {} layout(); };

  // reply: "CIDS" u32 seq, u16 w, u16 h, u8 fmt, u8 0, runs {u16 y, u16 n, pixels} ..., u16 0xFFFF
  function apply(buf) {
    const d = new DataView(buf), px = img.data;
    if (buf.byteLength < 14 || d.getUint32(0) !== 0x43494453) throw new Error('bad screen data');
    const newSeq = d.getUint32(4, true), w = d.getUint16(8, true), fmt = d.getUint8(12);
    const bpp = fmt === 1 ? 2 : 1;
    let o = 14, rows = 0;
    while (o + 2 <= buf.byteLength) {
      const y = d.getUint16(o, true);
      if (y === 0xFFFF) break;
      const n = d.getUint16(o + 2, true);
      o += 4;
      for (let r = 0; r < n; r++, rows++) {
        let p = (y + r) * W * 4;
        for (let x = 0; x < w; x++, p += 4) {
          if (fmt === 1) {
            const v = (d.getUint8(o) << 8) | d.getUint8(o + 1);
            const r5 = v >> 11, g6 = (v >> 5) & 63, b5 = v & 31;
            px[p] = (r5 << 3) | (r5 >> 2); px[p + 1] = (g6 << 2) | (g6 >> 4); px[p + 2] = (b5 << 3) | (b5 >> 2);
          } else {
            const v = d.getUint8(o);
            px[p] = ((v >> 5) * 255 / 7) | 0; px[p + 1] = (((v >> 2) & 7) * 255 / 7) | 0; px[p + 2] = (v & 3) * 85;
          }
          px[p + 3] = 255;
          o += bpp;
        }
      }
    }
    seq = newSeq;
    if (rows) ctx.putImageData(img, 0, 0);
    if (!gotFrame) { gotFrame = true; }
    state(fmt === 2 ? 'Live (reduced colors: low memory on the Cardputer)' : 'Live · click the screen to type on the Cardputer');
  }

  async function loop() {
    running = true;
    seq = 0;
    gotFrame = false;
    state('Connecting…');
    while (wanted()) {
      const t0 = performance.now();
      try {
        const r = await api('/screen?since=' + seq, { raw: true });
        if (r.status === 503) {
          state((await r.text()).trim() || 'The Cardputer cannot show its screen right now');
          await sleep(2000);
          seq = 0;
          continue;
        }
        if (!r.ok) throw new Error(r.status + ' ' + (await r.text()).trim());
        apply(await r.arrayBuffer());
        lastErr = '';
      } catch (e) {
        if (String(e) !== lastErr) state('Not connected: ' + (e.message || e));
        lastErr = String(e);
        seq = 0;
        await sleep(1500);
      }
      const wait = 120 - (performance.now() - t0);
      if (wait > 0) await sleep(wait);
    }
    running = false;
    if (!paused) api('/screen', { method: 'DELETE', raw: true }).catch(() => {});
    if (paused) state('Paused');
  }
  const sleep = (ms) => new Promise((res) => setTimeout(res, ms));
  const wanted = () => !paused && !$('panel').hidden && !$('p-screen').hidden && document.visibilityState === 'visible';

  function update() {
    if ($('p-screen').hidden) return;
    layout();
    if (wanted() && !running) loop();
  }
  document.addEventListener('visibilitychange', update);
  $('scr-pause').onclick = () => {
    paused = !paused;
    $('scr-pause').textContent = paused ? 'Resume' : 'Pause';
    if (paused) state('Paused');
    update();
  };

  // keys: sent one at a time, in order
  let keyChain = Promise.resolve();
  function sendKey(key, mods = 0) {
    keyChain = keyChain.then(() => api('/screen/key', { method: 'POST', body: JSON.stringify({ key, mods }), raw: true }))
      .catch((e) => state('Key not sent: ' + (e.message || e)));
  }
  const NAMED = new Set(['Enter', 'Escape', 'Backspace', 'Tab', 'Delete', 'ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight']);
  cv.addEventListener('keydown', (e) => {
    if (e.metaKey) return;                                  // ⌘ shortcuts belong to the IDE
    let key = null;
    if (e.key.length === 1 && e.key.charCodeAt(0) >= 32 && e.key.charCodeAt(0) < 127) key = e.key.charCodeAt(0);
    else if (NAMED.has(e.key) || /^F([1-9]|1[0-2])$/.test(e.key)) key = e.key;
    if (key === null) return;
    e.preventDefault();
    e.stopPropagation();
    const mods = (e.ctrlKey ? 4 : 0) | (e.altKey ? 8 : 0);
    sendKey(key, mods);
  });
  cv.addEventListener('mousedown', () => setTimeout(() => cv.focus()));
  $('scr-g0').onclick = () => { sendKey('G0'); cv.focus(); };
  $('scr-esc').onclick = () => { sendKey('Escape'); cv.focus(); };
  $('scr-shot').onclick = (e) => {
    const z = e.shiftKey ? 1 : 2;
    const c = document.createElement('canvas');
    c.width = W * z; c.height = H * z;
    const x = c.getContext('2d');
    x.imageSmoothingEnabled = false;
    x.drawImage(cv, 0, 0, c.width, c.height);
    const stamp = new Date().toISOString().replace(/[:T]/g, '-').slice(0, 19);
    c.toBlob((b) => {
      const a = document.createElement('a');
      a.href = URL.createObjectURL(b);
      a.download = `cardputer-${stamp}.png`;
      a.click();
      setTimeout(() => URL.revokeObjectURL(a.href), 1000);
    }, 'image/png');
  };
  return { update, sendKey };
})();
window.screenView = screenView;

/* ================= Python REPL on the Cardputer (PYTHON panel) ================= */

const pyRepl = (() => {
  const outEl = $('py-out'), inEl = $('py-in'), promptEl = $('py-prompt');
  const HIST_KEY = 'cide.pyHistory';
  let hist = [];
  try { hist = JSON.parse(localStorage.getItem(HIST_KEY) || '[]'); } catch {}
  let histPos = hist.length, draft = '';
  let active = false, following = false, since = null, partial = '', inTb = false, lastSent = null, liveEl = null;
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
  const state = (t, cls = 'dim') => { $('py-state').textContent = t; $('py-state').className = cls; };

  function add(text, cls) {
    const atBottom = outEl.scrollHeight - outEl.scrollTop - outEl.clientHeight < 30;
    const s = el('span', cls, text + '\n');
    outEl.insertBefore(s, liveEl);
    while (outEl.childNodes.length > 2000) outEl.removeChild(outEl.firstChild);
    if (atBottom) outEl.scrollTop = outEl.scrollHeight;
  }
  function addLine(t) {
    if (/^=== run #/.test(t) || /^[IWEDV] \(\d+\) /.test(t)) return;       // the runner's header, system logs
    const m = /^(>>> |\.\.\. )(.*)$/.exec(t);
    if (m) {
      inTb = false;
      const atBottom = outEl.scrollHeight - outEl.scrollTop - outEl.clientHeight < 30;
      outEl.insertBefore(el('span', 'pp', m[1]), liveEl);
      outEl.insertBefore(el('span', null, m[2] + '\n'), liveEl);
      if (atBottom) outEl.scrollTop = outEl.scrollHeight;
      return;
    }
    if (/^Traceback \(most recent call last\)/.test(t)) inTb = true;
    let cls = 'pout';
    if (inTb) { cls = 'perr'; if (!/^\s/.test(t) && !/^Traceback/.test(t)) inTb = false; }
    else if (/^(MicroPython |Tab completes)/.test(t)) cls = 'pdim';
    add(t, cls);
  }
  function feed(text) {
    partial += text.replace(/\x1b\[[0-9;]*[A-Za-z]/g, '').replace(/\r/g, '');
    const lines = partial.split('\n');
    partial = lines.pop();
    for (const l of lines) addLine(l);
    const prompt = /^(>>> |\.\.\. )$/.test(partial) ? partial : null;
    if (!liveEl) { liveEl = el('span', 'pout', ''); outEl.appendChild(liveEl); }
    liveEl.textContent = prompt ? '' : partial;
    if (prompt) {
      const was = promptEl.textContent;
      promptEl.textContent = prompt;
      state('● ready', 'ok');
      // a block goes on: indent like the last line, one level more after ':'
      if (prompt === '... ' && lastSent !== null && !inEl.value) {
        let ind = (/^ */.exec(lastSent) || [''])[0].length;
        if (/:\s*$/.test(lastSent)) ind += 4;
        if (!lastSent.trim()) ind = 0;
        inEl.value = ' '.repeat(ind);
      }
      if (was !== prompt || lastSent !== null) lastSent = null;
    } else if (active) state('● running… (Ctrl+C stops it)', 'warn');
  }

  async function status() {
    try { return await apiJson('/repl'); } catch { return { active: false }; }
  }
  async function follow() {
    if (following) return;
    following = true;
    try {
      if (since === null) {
        const info = await apiJson('/info');
        since = Math.max(0, (info.log_end || 0) - 4096);   // what it printed before this page opened
      }
      let checked = 0;
      while (active) {
        const lr = await api(`/log?since=${since}`);
        const text = await lr.text();
        since = +lr.headers.get('X-Next') || since;
        if (text) feed(text);
        if (Date.now() - checked > 1500) {
          checked = Date.now();
          const st = await status();
          if (!st.active) { active = false; break; }
        }
        if (!text) await sleep(text ? 0 : 150);
      }
    } catch (e) {
      add(e.message, 'perr');
    } finally {
      following = false;
      if (!active) { state('Python on the Cardputer: stopped'); promptEl.textContent = '>>> '; inEl.placeholder = 'Enter starts Python on the Cardputer'; }
    }
  }
  async function start() {
    state('starting…');
    const info = await apiJson('/info');
    if (!following) since = info.log_end || 0;
    const r = await api('/repl', { method: 'POST', raw: true });
    if (!r.ok) {
      const j = await r.json().catch(() => ({}));
      add(r.status === 409 ? 'Another app is running on the Cardputer: stop it first.' : 'Python did not start: ' + (j.error || r.status), 'perr');
      state('Python on the Cardputer: not started');
      return false;
    }
    active = true;
    inEl.placeholder = '';
    follow();
    for (let i = 0; i < 40 && !/^(>>> |\.\.\. )$/.test(partial); i++) await sleep(50);
    return true;
  }
  let sendChain = Promise.resolve();
  function sendLine(line) {
    sendChain = sendChain.then(async () => {
      if (!active && !(await start())) return;
      lastSent = line;
      const r = await api('/repl/line', { method: 'POST', body: line, raw: true });
      if (!r.ok) add('not sent: the Cardputer is busy', 'perr');
    }).catch((e) => add(e.message, 'perr'));
    return sendChain;
  }
  function remember(line) {
    if (line.trim() && hist[hist.length - 1] !== line) {
      hist.push(line);
      if (hist.length > 200) hist = hist.slice(-200);
      try { localStorage.setItem(HIST_KEY, JSON.stringify(hist)); } catch {}
    }
    histPos = hist.length;
    draft = '';
  }
  async function complete() {
    const pos = inEl.selectionStart, before = inEl.value.slice(0, pos);
    if (!before.trim()) { insert(' '.repeat(4 - (pos % 4))); return; }
    if (!active) return;
    const r = await api('/repl/complete', { method: 'POST', body: before, raw: true });
    if (!r.ok) return;
    const j = await r.json();
    if (j.insert) insert(j.insert);
    if (j.list && j.list.length) add(j.list.join('  '), 'pdim');
  }
  function insert(t) {
    const a = inEl.selectionStart, b = inEl.selectionEnd;
    inEl.value = inEl.value.slice(0, a) + t + inEl.value.slice(b);
    inEl.selectionStart = inEl.selectionEnd = a + t.length;
  }

  inEl.addEventListener('keydown', (e) => {
    if (e.key === 'Enter') {
      e.preventDefault();
      const line = inEl.value.trim() ? inEl.value : '';
      inEl.value = '';
      remember(line);
      sendLine(line);
    } else if (e.key === 'Tab' && !e.shiftKey && !e.metaKey && !e.ctrlKey) {
      e.preventDefault();
      complete();
    } else if (e.key === 'ArrowUp' && histPos > 0) {
      e.preventDefault();
      if (histPos === hist.length) draft = inEl.value;
      inEl.value = hist[--histPos];
    } else if (e.key === 'ArrowDown' && histPos < hist.length) {
      e.preventDefault();
      inEl.value = ++histPos === hist.length ? draft : hist[histPos];
    } else if (e.key === 'c' && e.ctrlKey && !e.metaKey && inEl.selectionStart === inEl.selectionEnd) {
      e.preventDefault();
      inEl.value = '';
      if (active) api('/repl/interrupt', { method: 'POST', raw: true });
    } else if (e.key === 'Backspace' && inEl.selectionStart === inEl.selectionEnd) {
      const pos = inEl.selectionStart, before = inEl.value.slice(0, pos);
      if (pos && pos % 4 === 0 && /^ +$/.test(before)) {          // in the indentation: one level back
        e.preventDefault();
        inEl.value = inEl.value.slice(0, pos - 4) + inEl.value.slice(pos);
        inEl.selectionStart = inEl.selectionEnd = pos - 4;
      }
    } else return;
    e.stopPropagation();
  });
  // a pasted block: every line goes in order
  inEl.addEventListener('paste', (e) => {
    const t = (e.clipboardData || window.clipboardData).getData('text');
    if (!t.includes('\n')) return;
    e.preventDefault();
    const a = inEl.selectionStart;
    const lines = (inEl.value.slice(0, a) + t + inEl.value.slice(inEl.selectionEnd)).replace(/\r/g, '').replace(/\n$/, '').split('\n');
    inEl.value = '';
    for (const l of lines) { remember(l); sendLine(l); }
  });
  $('py-stop').onclick = async () => { await api('/repl', { method: 'DELETE', raw: true }).catch(() => {}); };
  $('py-restart').onclick = async () => {
    if (active) {
      await api('/repl', { method: 'DELETE', raw: true }).catch(() => {});
      for (let i = 0; i < 60 && (await status()).active; i++) await sleep(100);
      active = false;
    }
    outEl.textContent = '';
    liveEl = null;
    partial = '';
    await start();
    inEl.focus();
  };

  async function show() {
    const st = await status();
    if (st.active) {
      active = true;
      inEl.placeholder = '';
      follow();
    } else if (!active) state('Python on the Cardputer: not started');
  }
  return { show };
})();
window.pyRepl = pyRepl;

/* ================= modal dialogs ================= */

function modal({ title, body, ok = 'OK', danger = false, cancel = true }) {
  return new Promise((resolve) => {
    $('m-title').textContent = title;
    const b = $('m-body');
    b.innerHTML = '';
    if (typeof body === 'string') { b.textContent = body; b.style.whiteSpace = 'pre-wrap'; } else if (body) { b.style.whiteSpace = ''; b.appendChild(body); }
    $('m-ok').textContent = ok;
    $('m-ok').className = danger ? 'danger' : 'primary';
    $('m-cancel').hidden = !cancel;
    $('modal').hidden = false;
    const first = b.querySelector('input, select');
    setTimeout(() => (first || $('m-ok')).focus(), 30);
    const done = (v) => { $('modal').hidden = true; document.removeEventListener('keydown', key, true); resolve(v); };
    const key = (e) => {
      if (e.key === 'Escape') { e.preventDefault(); e.stopPropagation(); done(false); }
      if (e.key === 'Enter' && e.target.tagName !== 'SELECT') { e.preventDefault(); e.stopPropagation(); done(true); }
    };
    document.addEventListener('keydown', key, true);
    $('m-ok').onclick = () => done(true);
    $('m-cancel').onclick = () => done(false);
  });
}
async function ask(title, label, value = '') {
  const f = el('div');
  const i = el('input');
  i.value = value;
  f.append(el('label', null, label), i);
  setTimeout(() => { const dot = value.lastIndexOf('.'); i.setSelectionRange(0, dot > 0 ? dot : value.length); }, 40);
  return (await modal({ title, body: f })) ? i.value.trim() : null;
}
const confirmDlg = (title, text, ok = 'Delete') => modal({ title, body: text, ok, danger: true });

/* ================= compiler worker ================= */

const worker = new Worker('worker.js');
let reqId = 0;
const pending = new Map();
worker.onmessage = (e) => { const p = pending.get(e.data.id); if (p) { pending.delete(e.data.id); p(e.data); } };
const askWorker = (msg) => new Promise((res) => { const id = ++reqId; pending.set(id, res); worker.postMessage({ ...msg, id }); });
const compilerReady = askWorker({ type: 'init' }).then((r) => {
  if (r.fatal) { line(`C compiler failed to load: ${r.fatal}`, 'err'); return false; }
  line(`C compiler ready (${Math.round(r.loadMs)} ms)`, 'dim');
  return true;
});

/* ================= editor + tabs ================= */

const vimMode = new Compartment();
const prefsComp = new Compartment();
const themeComp = new Compartment();
const roComp = new Compartment();

/* ---- IDE settings: SD card CardputerIDE/ide/settings.json (cached in localStorage for a fast start) ---- */
const DEFAULT_SETTINGS = { theme: 'dark', leader: 'space', vim: false, autoSave: false, liveCheck: true, hoverInfo: true, fontSize: 13.5, tabSize: 4, wordWrap: false,
  readOnly: ['CardputerIDE/www', 'CardputerIDE/apps'], keybindings: {} };
let settings = { ...DEFAULT_SETTINGS };
try { settings = parseSettings(localStorage.getItem('cide.settings') || '{}'); } catch { /* ignore */ }
if (localStorage.getItem('cide.vim') === '1') settings.vim = true;
let useVim = !!settings.vim;
const settingsText = () => JSON.stringify(settings, null, 2) + '\n';
let saveTimer = 0;
function saveSettings() {
  localStorage.setItem('cide.settings', JSON.stringify(settings));
  clearTimeout(saveTimer);
  saveTimer = setTimeout(async () => {
    try {
      await fsWrite(SETTINGS_PATH, settingsText());
      const t = tabs.find((x) => x.path === SETTINGS_PATH);
      if (t && !t.dirty) syncTab(t, settingsText());
    } catch (e) { line(`cannot save settings: ${e.message}`, 'err'); }
  }, 300);
}
function parseSettings(text) {
  const o = JSON.parse(text);
  if (!o || typeof o !== 'object' || Array.isArray(o)) throw new Error('settings.json must be a JSON object');
  // 0.9.2: SD folder cpx/ became CardputerIDE/
  if (Array.isArray(o.readOnly)) {
    o.readOnly = o.readOnly.filter((x) => !/cpx_platform\.bin$/.test(x)).map((x) => String(x).replace(/^\/?cpx(\/|$)/, 'CardputerIDE$1'));
  }
  return { ...DEFAULT_SETTINGS, ...o };
}
async function loadSettings() {
  try {
    settings = parseSettings(await fsRead(SETTINGS_PATH));
    localStorage.setItem('cide.settings', JSON.stringify(settings));
  } catch (e) {
    if (!/404|not found|no such/i.test(e.message)) line(`settings.json: ${e.message} (using defaults)`, 'warn');
    else saveSettings();                       // first run: create the file
  }
  applySettings();
}
/* ---- UI scale: per browser (localStorage), everything in style.css is px * --s ----
   Touch screens start at 125%. Narrow windows (< 900 px at that scale, e.g. a tablet held
   upright) get the side bar as a drawer over the editor. */
const UI_SCALES = [0.8, 0.9, 1, 1.1, 1.2, 1.25, 1.3, 1.4, 1.5, 1.6, 1.75, 1.8, 2];
const touchFirst = matchMedia('(pointer: coarse)').matches && !matchMedia('(any-pointer: fine)').matches;
let uiScale = (() => {
  const v = +localStorage.getItem('cide.uiScale');
  return v >= 0.8 && v <= 2 ? v : touchFirst ? 1.25 : 1;
})();
const S = (n) => n * uiScale;                     // scaled px for JS-made styles
function applyUiScale() {
  document.documentElement.style.setProperty('--s', String(uiScale));
  layoutMode();
}
function setUiScale(v) {
  uiScale = Math.round(Math.max(0.8, Math.min(2, v)) * 100) / 100;
  localStorage.setItem('cide.uiScale', String(uiScale));
  applyUiScale();
  applySettings();                                // the editor font follows
  setRun(`UI scale: ${Math.round(uiScale * 100)}%`);
}
function stepUiScale(d) {
  if (!d) return setUiScale(touchFirst ? 1.25 : 1);
  const i = UI_SCALES.findIndex((x) => x >= uiScale - 0.001);
  const j = Math.max(0, Math.min(UI_SCALES.length - 1, (i < 0 ? UI_SCALES.length - 1 : i) + d));
  setUiScale(UI_SCALES[j]);
}
let narrow = null;
function layoutMode() {
  const n = innerWidth / uiScale < 900;
  if (n === narrow) return;
  narrow = n;
  document.documentElement.classList.toggle('narrow', n);
  if (n) { $('sidebar').hidden = true; $('sash').hidden = true; }   // a drawer: closed to start
  else { $('sidebar').hidden = false; $('sash').hidden = false; $('sidebar').style.width = ''; }
}
addEventListener('resize', layoutMode);
// the on-screen keyboard shrinks the visual viewport: keep the IDE inside it
if (window.visualViewport) {
  const fit = () => document.documentElement.style.setProperty('--app-h', `${visualViewport.height}px`);
  visualViewport.addEventListener('resize', fit);
  fit();
}
document.documentElement.classList.toggle('touch', touchFirst);
const closeDrawer = () => { if (narrow && !$('sidebar').hidden) { $('sidebar').hidden = true; $('sash').hidden = true; } };

const prefsExt = () => [
  EditorState.tabSize.of(Math.max(1, Math.min(16, +settings.tabSize || 4))),
  indentUnit.of(' '.repeat(Math.max(1, Math.min(8, +settings.tabSize || 4)))),
  settings.wordWrap ? EditorView.lineWrapping : [],
  EditorView.theme({ '&': { fontSize: `${S(Math.max(8, Math.min(32, +settings.fontSize || 13.5)))}px` } }),
];
/* ---- theme: dark / light / system ---- */
const darkMq = matchMedia('(prefers-color-scheme: dark)');
const resolvedTheme = () => (settings.theme === 'system' ? (darkMq.matches ? 'dark' : 'light') : settings.theme === 'light' ? 'light' : 'dark');
const lightEditor = EditorView.theme({
  '&': { backgroundColor: '#ffffff', color: '#1f1f1f' },
  '.cm-gutters': { backgroundColor: '#ffffff', color: '#6e7681', border: 'none' },
  '.cm-activeLine': { backgroundColor: '#f3f6fb' }, '.cm-activeLineGutter': { backgroundColor: '#f3f6fb' },
  '.cm-selectionBackground, &.cm-focused .cm-selectionBackground': { backgroundColor: '#add6ff !important' },
  '.cm-cursor': { borderLeftColor: '#1f1f1f' },
}, { dark: false });
const darkEditor = [oneDark, EditorView.theme({ '&': { backgroundColor: '#1f1f1f' }, '.cm-gutters': { backgroundColor: '#1f1f1f' } }, { dark: true })];
const themeExt = () => (resolvedTheme() === 'light' ? lightEditor : darkEditor);
function applyTheme() {
  document.documentElement.dataset.theme = resolvedTheme();
}
darkMq.addEventListener('change', () => { if (settings.theme === 'system') applySettings(); });
function cycleTheme() {
  const order = ['dark', 'light', 'system'];
  settings.theme = order[(order.indexOf(settings.theme) + 1) % 3];
  applySettings(); saveSettings();
  setRun(`theme: ${settings.theme}`);
}

function applySettings() {
  setLeader(settings.leader);
  keymapReady && keys.setOverrides(settings.keybindings);
  useVim = !!settings.vim;
  applyTheme();
  for (const t of tabs) if (t.kind === 'text') {
    t.state = t.state.update({ effects: [vimMode.reconfigure(useVim ? vim() : []), prefsComp.reconfigure(prefsExt()), themeComp.reconfigure(themeExt())] }).state;
  }
  const t = activeTab();
  if (t && t.kind === 'text') view.setState(t.state);
  $('sb-vim').textContent = useVim ? 'VIM' : 'vim off';
  if (!$('settings-dlg').hidden && sdTab === 'editor') renderSettingsDlg();
}
const langOf = (path) => {
  const ext = path.split('.').pop().toLowerCase();
  if (['c', 'h'].includes(ext)) return 'c';
  if (ext === 'py' || ext === 'pyi') return 'py';
  return 'text';
};
const LANG_NAME = { c: 'C', py: 'Python', text: 'Plain Text' };
const TEXT_EXT = new Set(['c', 'h', 'py', 'txt', 'md', 'json', 'js', 'mjs', 'css', 'html', 'htm', 'csv', 'ini', 'cfg', 'conf',
  'log', 'toml', 'yml', 'yaml', 'example', 'sh', 'xml', 'svg', 'cpp', 'hpp', 'imported', 'gitignore']);
const IMG_EXT = new Set(['png', 'jpg', 'jpeg', 'gif', 'bmp', 'webp', 'ico']);

function extensions(lang, ro = false) {
  return [
    vimMode.of(useVim ? vim() : []),
    prefsComp.of(prefsExt()),
    roComp.of(ro ? EditorState.readOnly.of(true) : []),   // edits blocked; cursor, selection, search and Vim moves still work
    lineNumbers(), highlightActiveLineGutter(), foldGutter(), lintGutter(),
    history(), drawSelection(), indentOnInput(), bracketMatching(), closeBrackets(),
    autocompletion(), highlightActiveLine(), highlightSelectionMatches(),
    syntaxHighlighting(defaultHighlightStyle, { fallback: true }),
    lang === 'c' ? cpp() : lang === 'py' ? python() : [],
    lang === 'c' || lang === 'py' ? [navHover, navClick, navCompleteExt] : [],
    themeComp.of(themeExt()),
    keymap.of([...closeBracketsKeymap, ...defaultKeymap, ...searchKeymap, ...historyKeymap, indentWithTab]),
    EditorView.updateListener.of((u) => {
      const t = activeTab();
      if (!t || t.kind !== 'text') return;
      t.state = u.state;
      if (u.docChanged) {
        const dirty = u.state.doc.toString() !== t.saved;
        if (dirty !== t.dirty) { t.dirty = dirty; renderTabs(); }
        if (dirty) localStorage.setItem('cide.draft:' + t.path, u.state.doc.toString());
        else localStorage.removeItem('cide.draft:' + t.path);
        if (dirty) scheduleAutoSave(t);
        scheduleLiveCheck(t);
      }
      if (u.selectionSet && !u.docChanged && !useVim && !jl.moving) {
        const a = u.startState.doc.lineAt(u.startState.selection.main.head), b = u.state.doc.lineAt(u.state.selection.main.head);
        if (Math.abs(a.number - b.number) >= 8) pushJump({ path: t.path, sdk: t.sdk, line: a.number, col: u.startState.selection.main.head - a.from });
      }
      if (u.selectionSet || u.docChanged) updatePos(u.state);
    }),
  ];
}

const view = new EditorView({ parent: $('editor') });
Vim.defineEx('write', 'w', () => saveTab(activeTab()));
Vim.defineEx('wall', 'wa', () => saveAll());
Vim.defineEx('make', 'mak', () => build());
Vim.defineEx('quit', 'q', () => closeTab(activeTab()));

const tabs = [];          // {path, kind: 'text'|'image'|'binary', state, saved, dirty, lang, size, diags}
let active = -1;
const activeTab = () => tabs[active] || null;

function updatePos(state) {
  const pos = state.selection.main.head;
  const l = state.doc.lineAt(pos);
  $('sb-pos').textContent = `Ln ${l.number}, Col ${pos - l.from + 1}`;
}

function renderTabs() {
  const bar = $('tabs');
  bar.innerHTML = '';
  tabs.forEach((t, i) => {
    const d = el('div', 'tab' + (i === active ? ' active' : '') + (t.dirty ? ' dirty' : ''));
    d.title = t.path;
    if (t.kind === 'settings') d.append(el('span', 'ficon', '⚙'), el('span', null, 'Settings'));
    else d.append(fileIcon(baseName(t.path), false), el('span', null, baseName(t.path)));
    if (t.sdk) { const h = el('span', 'hint ro', '🔒 SDK'); h.title = `${t.sdk} (inside the IDE's toolchain, read-only)`; d.append(h); }
    else if (t.ro) { const h = el('span', 'hint ro', '🔒 read-only'); h.title = 'Click to allow editing'; h.onclick = (e) => { e.stopPropagation(); unlockTab(t); }; d.append(h); }
    if (tabs.filter((o) => baseName(o.path) === baseName(t.path)).length > 1) d.append(el('span', 'hint', cachedProjectOf(t.path)?.name || parentOf(t.path).split('/').pop()));
    const x = el('span', 'x');
    x.onclick = (e) => { e.stopPropagation(); closeTab(t); };
    d.append(x);
    d.onclick = () => switchTab(i);
    d.onauxclick = (e) => { if (e.button === 1) closeTab(t); };
    bar.appendChild(d);
  });
  const t = activeTab();
  $('welcome').hidden = !!t;
  $('editor').style.visibility = t && t.kind === 'text' ? 'visible' : 'hidden';
  $('viewer').hidden = !t || t.kind === 'text';
  $('sb-lang').textContent = t && t.lang ? LANG_NAME[t.lang] || '' : '';
  if (!t || t.kind !== 'text') $('sb-pos').textContent = '';
  document.title = t ? `${t.dirty ? '● ' : ''}${t.kind === 'settings' ? 'Settings' : baseName(t.path)} — CardputerIDE` : 'CardputerIDE';
}

function switchTab(i) {
  if (!jl.moving && i !== active && activeTab()?.kind === 'text' && tabs[i]?.kind === 'text') pushJump(curLoc());
  active = i;
  const t = activeTab();
  if (t && t.kind === 'text' && !t.dirty && !t.sdk) {
    fsRead(t.path).then((text) => { if (activeTab() === t) syncTab(t, text); }).catch(() => {});
  }
  if (t && t.kind === 'text') {
    view.setState(t.state);
    updatePos(t.state);
    showDiagnosticsFor(t);
    if (!t.liveChecked) scheduleLiveCheck(t, 0);
    setTimeout(() => view.focus(), 0);
  } else if (t) {
    showViewer(t);
  }
  if (t && t.path.startsWith('/')) revealInTree(t.path);
  syncProject();
  renderTabs();
}

async function openFile(path, { line: goLine, asText = false } = {}) {
  closeDrawer();
  const i = tabs.findIndex((t) => t.path === path);
  if (i >= 0) { switchTab(i); if (goLine) gotoLine(goLine); return; }
  const name = baseName(path);
  const ext = name.includes('.') ? name.split('.').pop().toLowerCase() : '';
  const node = nodes.get(path);
  const size = node ? node.size : 0;
  let kind = 'binary', text = '';
  if (IMG_EXT.has(ext)) kind = 'image';
  else if (ext === 'csv' && !asText && !goLine) kind = 'chart';     // the Logger's files: charts first
  else if ((TEXT_EXT.has(ext) || !ext || size < 64 * 1024) && size <= 512 * 1024) {
    try {
      const r = await api(fsUrl(path));
      const buf = new Uint8Array(await r.arrayBuffer());
      if (!buf.includes(0)) { kind = 'text'; text = new TextDecoder().decode(buf); }
    } catch (e) { line(e.message, 'err'); return; }
  }
  const lang = langOf(path);
  const ro = isSystem(path);
  const t = { path, kind, lang, size, ro, saved: text, dirty: false, diags: problems.filter((d) => d.path === path) };
  if (kind === 'text') {
    const draft = localStorage.getItem('cide.draft:' + path);
    let doc = text;
    if (draft !== null && draft !== text &&
        await modal({ title: 'Unsaved changes', body: `${name} has unsaved changes from an earlier session. Restore them?`, ok: 'Restore' })) {
      doc = draft;
    } else localStorage.removeItem('cide.draft:' + path);
    t.state = EditorState.create({ doc, extensions: extensions(lang, ro) });
    t.dirty = doc !== text;
  }
  tabs.push(t);
  switchTab(tabs.length - 1);
  if (goLine) gotoLine(goLine);
}

function gotoLine(n) {
  const doc = view.state.doc;
  if (n < 1 || n > doc.lines) return;
  const l = doc.line(n);
  view.dispatch({ selection: { anchor: l.from }, scrollIntoView: true });
  view.focus();
}

function showViewer(t) {
  const v = $('viewer');
  v.innerHTML = '';
  v.className = '';
  if (t.kind === 'chart') {
    v.append(el('p', null, 'Loading…'));
    api(fsUrl(t.path)).then((r) => r.text()).then((text) => {
      if (activeTab() !== t) return;
      renderCsvChart(v, text, {
        name: baseName(t.path),
        buttons: [['Open as Text', () => csvAsText(t)], ['Reload', () => showViewer(t)], ['Download', () => download(t.path)]],
      });
    }).catch((e) => { v.innerHTML = ''; v.append(el('p', null, e.message)); });
    return;
  }
  v.append(el('h3', null, baseName(t.path)), el('p', null, `${t.path} · ${fmtSize(t.size)}`));
  if (t.kind === 'image') {
    const img = el('img');
    api(fsUrl(t.path)).then((r) => r.blob()).then((b) => { img.src = URL.createObjectURL(b); });
    v.append(img);
  } else {
    v.append(el('p', null, t.ro ? 'CardputerIDE file — read-only in the IDE.' : 'This file is not shown in the editor (binary or too large).'));
  }
  const dl = el('button', null, 'Download');
  dl.onclick = () => download(t.path);
  v.append(el('br'), dl);
}

/* a CSV shown as a chart <-> the same file in the editor */
async function csvAsText(t) {
  const text = await fsRead(t.path);
  t.kind = 'text';
  t.saved = text;
  t.dirty = false;
  t.state = EditorState.create({ doc: text, extensions: extensions(t.lang, t.ro) });
  switchTab(tabs.indexOf(t));
}
function csvAsChart(t = activeTab()) {
  if (!t || !/\.csv$/i.test(t.path)) return;
  if (t.dirty) { line('save the file first', 'err'); return; }
  t.kind = 'chart';
  t.state = null;
  switchTab(tabs.indexOf(t));
}

async function unlockTab(t = activeTab()) {
  if (!t || !t.ro || t.sdk || !(await guardRO(t.path, 'Edit'))) return;
  t.ro = false;
  if (t.kind === 'text') {
    t.state = t.state.update({ effects: roComp.reconfigure([]) }).state;
    if (t === activeTab()) { view.setState(t.state); view.focus(); }
  }
  renderTabs();
}
async function closeTab(t) {
  if (!t) return;
  if (t.dirty) {
    const r = await modal({ title: 'Unsaved changes', body: `Save changes to ${baseName(t.path)}?`, ok: 'Save' });
    if (r) { if (!(await saveTab(t))) return; } else localStorage.removeItem('cide.draft:' + t.path);
  }
  const i = tabs.indexOf(t);
  if (i < 0) return;
  tabs.splice(i, 1);
  clearTimeout(t.liveTimer);
  if (problems.some((p) => p.live && p.path === t.path)) setProblems(problems.filter((p) => !(p.live && p.path === t.path)));
  if (active >= tabs.length) active = tabs.length - 1;
  else if (i < active) active--;
  if (active >= 0) switchTab(active); else renderTabs();
}

const tabText = (t) => (t === activeTab() ? view.state : t.state).doc.toString();

async function saveTab(t, auto = false) {
  if (!t || t.kind !== 'text') return true;
  if (t.ro) return false;
  clearTimeout(t.autoTimer);
  if (t.saving) { await t.saving; if (!t.dirty) return true; }   // one write at a time per file
  const text = tabText(t);
  if (t.path === SETTINGS_PATH) {
    try { parseSettings(text); } catch (e) { line(`settings.json not saved: ${e.message}`, 'err'); showPanel('output'); return false; }
  }
  let done;
  t.saving = new Promise((r) => { done = r; });
  try {
    await fsWrite(t.path, text);
    if (t.path === SETTINGS_PATH) { settings = parseSettings(text); localStorage.setItem('cide.settings', JSON.stringify(settings)); applySettings(); }
    t.saved = text;
    liveFiles.set(t.path, text);
    if (baseName(t.path) === APP_JSON) { projCache.delete(parentOf(t.path)); syncProject(); }
    projectOf(t.path).then((p) => { if (p && isBuilt(p) && !isChanged(p.id)) { localStorage.setItem(changedKey(p.id), '1'); renderProject(); } });
    t.dirty = tabText(t) !== text;            // typed on while it was being written
    if (!t.dirty) localStorage.removeItem('cide.draft:' + t.path);
    renderTabs();
    setRun(`${auto ? 'auto-saved' : 'saved'} ${baseName(t.path)}`);
    if (!auto) refreshDir(parentOf(t.path));
    if (t.dirty) scheduleAutoSave(t);
    return true;
  } catch (e) {
    if (!auto || Date.now() - (saveTab.lastAutoErr || 0) > 10000) {   // offline: once per 10 s, not per pause
      line(`${auto ? 'auto-save: ' : ''}${e.message}`, 'err');
      if (auto) saveTab.lastAutoErr = Date.now();
    }
    return false;
  } finally { t.saving = null; done(); }
}

/* Auto save (Settings > Editor): a file is written 1 s after the typing stops, and when
 * the IDE goes to the background. settings.json is left to a manual save: it is only
 * valid JSON now and then while it is being typed. */
const AUTO_SAVE_MS = 1000;
function scheduleAutoSave(t) {
  if (!settings.autoSave || t.ro || t.kind !== 'text' || t.path === SETTINGS_PATH) return;
  clearTimeout(t.autoTimer);
  t.autoTimer = setTimeout(() => { if (t.dirty && tabs.includes(t)) saveTab(t, true); }, AUTO_SAVE_MS);
}
function autoSaveAll() {
  if (!settings.autoSave) return;
  for (const t of tabs) if (t.dirty && !t.ro && t.kind === 'text' && t.path !== SETTINGS_PATH) saveTab(t, true);
}
document.addEventListener('visibilitychange', () => { if (document.visibilityState === 'hidden') autoSaveAll(); });

/* Live check (Settings > Editor): C through the browser compiler, Python through the
 * device's own MicroPython compiler (pycheck.wasm). Both run in the compiler worker on
 * the editor's text, 0.7 s after typing stops; the Cardputer is not asked anything
 * (a header the C file includes is read once from it and then kept). */
const LIVE_MS = 700;
const liveFiles = new Map();                     // path -> text: headers read once
const liveLang = (p) => (/\.c$/i.test(p) ? 'c' : /\.py$/i.test(p) ? 'py' : null);
function scheduleLiveCheck(t, ms = LIVE_MS) {
  if (settings.liveCheck === false || !t || t.kind !== 'text' || !liveLang(t.path)) return;
  clearTimeout(t.liveTimer);
  t.liveTimer = setTimeout(() => liveCheck(t), ms);
}
async function liveHeaders(dir, text) {
  const out = {};
  for (const m of text.matchAll(/^\s*#\s*include\s*"([^"]+)"/gm)) {
    const p = `${dir}/${m[1]}`;
    const open = tabs.find((x) => x.path === p && x.kind === 'text');
    if (open) { out[m[1]] = tabText(open); continue; }
    if (!liveFiles.has(p)) liveFiles.set(p, await fsRead(p).catch(() => null));
    if (liveFiles.get(p) != null) out[m[1]] = liveFiles.get(p);
  }
  return out;
}
const dirNames = (dir) => {
  const n = nodes.get(dir);
  return n && n.children ? n.children.map((p) => nodes.get(p)?.name).filter(Boolean) : null;
};
// imports the device can't satisfy: not one of its modules, not a .py next to this one
function importWarnings(path, text) {
  const names = dirNames(parentOf(path));
  if (!names) return [];                         // folder not listed yet: don't guess
  const local = new Set(names.filter((n) => n.endsWith('.py')).map((n) => n.slice(0, -3)));
  const out = [];
  text.split('\n').forEach((l, i) => {
    const m = /^\s*(?:import\s+(.+)|from\s+([\w.]+)\s+import\b)/.exec(l.replace(/#.*/, ''));
    if (!m) return;
    const mods = m[1] ? m[1].split(',').map((x) => x.trim().split(/\s+/)[0]) : [m[2]];
    for (const mod of mods) {
      const root = mod.split('.')[0];
      if (!root || PY_MODULES.includes(root) || pyLibs.has(root) || local.has(root)) continue;
      out.push({ path, line: i + 1, col: l.indexOf(root), len: root.length, severity: 'warning', live: true,
        message: `no module '${root}' on the Cardputer` });
    }
  });
  return out;
}
async function liveCheck(t) {
  if (!tabs.includes(t) || settings.liveCheck === false || !(await compilerReady)) return;
  const lang = liveLang(t.path);
  const text = tabText(t), name = baseName(t.path), dir = parentOf(t.path);
  const seq = (t.liveSeq = (t.liveSeq || 0) + 1);
  let r;
  if (lang === 'c') {
    const headers = await liveHeaders(dir, text);
    const others = (dirNames(dir) || []).filter((n) => n.endsWith('.c') && n !== name);
    const link = /\bmain\s*\(/.test(text) && dirNames(dir) !== null && !others.length;
    r = await askWorker({ type: 'checkC', name, text, headers, link });
  } else {
    r = await askWorker({ type: 'checkPy', name, text });
  }
  if (seq !== t.liveSeq || !tabs.includes(t) || r.fatal || !r.diagnostics) return;   // typed on since
  t.liveChecked = true;
  let live = r.diagnostics.map((d) => ({ ...d, path: t.path, live: true }));
  if (lang === 'c') live = await includeHints(t.path, live);
  if (seq !== t.liveSeq || !tabs.includes(t)) return;
  if (lang === 'py') { await sdkIndex(); live.push(...importWarnings(t.path, text)); }
  setProblems([...problems.filter((p) => p.path !== t.path), ...live]);
}
function setLiveCheck(on) {
  setIde('liveCheck', on);
  if (on) { for (const t of tabs) t.liveChecked = false; scheduleLiveCheck(activeTab(), 0); }
  else setProblems(problems.filter((p) => !p.live));
}
async function saveAll(prefix = '') {
  for (const t of tabs) if (t.dirty && t.path.startsWith(prefix)) if (!(await saveTab(t))) return false;
  return true;
}
function setVim(on) {
  settings.vim = !!on;
  localStorage.removeItem('cide.vim');
  applySettings();
  saveSettings();
}
$('sb-vim').onclick = () => setVim(!useVim);

/* ================= explorer tree ================= */

const nodes = new Map();    // path -> {path, name, dir, size, children: [paths]|null, open}
let selected = null;
nodes.set('/', { path: '/', name: 'SD', dir: true, children: null, open: true });

function fmtSize(n) { return n < 1024 ? `${n} B` : n < 1048576 ? `${(n / 1024).toFixed(1)} KB` : `${(n / 1048576).toFixed(1)} MB`; }
function fileIcon(name, dir, open) {
  const s = el('span', 'ficon');
  if (dir) { s.textContent = open ? '▾' : '▸'; s.style.color = '#c5c5c5'; s.style.fontSize = `${S(11)}px`; return s; }
  const ext = name.includes('.') ? name.split('.').pop().toLowerCase() : '';
  const map = { c: ['C', '#519aba'], h: ['h', '#a074c4'], py: ['py', '#ffca28'], wasm: ['wa', '#654ff0'], bin: ['01', '#8b8b8b'],
    elf: ['elf', '#8b8b8b'], gz: ['gz', '#8b8b8b'], json: ['{}', '#cbcb41'], md: ['M', '#519aba'], txt: ['≡', '#bbb'],
    html: ['<>', '#e37933'], js: ['JS', '#cbcb41'], css: ['#', '#519aba'], png: ['▣', '#a074c4'], jpg: ['▣', '#a074c4'] };
  const [t, c] = map[ext] || ['·', '#8b8b8b'];
  s.textContent = t;
  s.style.color = c;
  return s;
}

// firmware/IDE bookkeeping that the explorer does not show
const HIDDEN = new Set(['/CardputerIDE/.run', '/CardputerIDE/.tutorials']);
async function loadDir(path) {
  const n = nodes.get(path);
  if (!n) return;
  try {
    const list = await fsList(path);
    list.sort((a, b) => (isSystem(join(path, a.name)) - isSystem(join(path, b.name))) || (b.dir - a.dir) || a.name.localeCompare(b.name));
    const kids = [];
    for (const e of list) {
      const p = join(path, e.name);
      if (HIDDEN.has(p)) continue;
      const old = nodes.get(p);
      nodes.set(p, { path: p, name: e.name, dir: e.dir, size: e.size, children: old ? old.children : null, open: old ? old.open : false });
      kids.push(p);
    }
    n.children = kids;
    projCache.delete(path);                 // its app.json may have come or gone
  } catch (e) {
    n.children = [];
    line(e.message, 'err');
  }
}
async function refreshDir(path) {
  const n = nodes.get(path);
  if (n && n.children) { await loadDir(path); renderTree(); syncProject(); }
}
async function expand(path, open = true) {
  const n = nodes.get(path);
  if (!n || !n.dir) return;
  n.open = open;
  if (open && !n.children) await loadDir(path);
  renderTree();
}
async function revealInTree(path) {
  const parts = path.split('/').filter(Boolean);
  let cur = '';
  for (let i = 0; i < parts.length - 1; i++) {
    cur += '/' + parts[i];
    const n = nodes.get(cur);
    if (!n) return;
    if (!n.open || !n.children) { n.open = true; if (!n.children) await loadDir(cur); }
  }
  selected = path;
  renderTree();
  const row = document.querySelector(`#tree .row[data-path="${CSS.escape(path)}"]`);
  if (row) row.scrollIntoView({ block: 'nearest' });
}

function renderTree() {
  const tree = $('tree');
  const scroll = tree.scrollTop;
  tree.innerHTML = '';
  const walk = (path, depth) => {
    const n = nodes.get(path);
    if (!n || !n.children) return;
    for (const p of n.children) {
      const c = nodes.get(p);
      const sys = isSystem(p);
      const row = el('div', 'row' + (p === selected ? ' sel' : '') + (sys ? ' sys' : ''));
      row.dataset.path = p;
      row.style.paddingLeft = `${S(8 + depth * 12)}px`;
      row.draggable = true;
      if (sys) row.title = 'read-only (settings.json → readOnly)';
      row.append(fileIcon(c.name, c.dir, c.open), el('span', 'name', c.name));
      if (sys && parentOf(p) !== '/' && !isSystem(parentOf(p))) row.append(el('span', 'lock', '🔒'));
      if (!c.dir) row.append(el('span', 'size', fmtSize(c.size)));
      if (c.dir && isProjectDir(p)) {                 // a project: its name from app.json
        row.classList.add('proj');
        row.querySelector('.name').style.color = '#e8b46b';
        row.querySelector('.name').textContent = `▣ ${c.name}`;
        const pj = projCache.get(p);
        if (pj) { if (pj.name !== c.name) row.append(el('span', 'pjname', pj.name)); row.title = `App "${pj.name}" (${pj.lang === 'py' ? 'Python' : 'C'})`; }
        else if (!projCache.has(p)) projectAt(p).then((x) => { if (x) renderTree(); });
      }
      tree.appendChild(row);
      if (c.dir && c.open) walk(p, depth + 1);
    }
  };
  walk('/', 0);
  tree.scrollTop = scroll;
}

/* touch: a long press opens the context menu (iOS has no contextmenu event) */
let lpSuppress = false;
function longPress(elm) {
  let t = null, x0 = 0, y0 = 0;
  elm.addEventListener('pointerdown', (e) => {
    if (e.pointerType !== 'touch') return;
    x0 = e.clientX; y0 = e.clientY;
    clearTimeout(t);
    const target = e.target;
    t = setTimeout(() => {
      t = null;
      lpSuppress = true;
      target.dispatchEvent(new MouseEvent('contextmenu', { bubbles: true, cancelable: true, clientX: x0, clientY: y0 }));
    }, 500);
  });
  elm.addEventListener('pointermove', (e) => { if (t && Math.hypot(e.clientX - x0, e.clientY - y0) > 10) { clearTimeout(t); t = null; } });
  for (const ev of ['pointerup', 'pointercancel']) elm.addEventListener(ev, () => { clearTimeout(t); t = null; });
  elm.addEventListener('click', (e) => { if (lpSuppress) { lpSuppress = false; e.stopPropagation(); e.preventDefault(); } }, true);
}
longPress($('tree'));
$('center').addEventListener('pointerdown', () => closeDrawer());

$('tree').addEventListener('click', (e) => {
  const row = e.target.closest('.row');
  if (!row) return;
  const p = row.dataset.path;
  selected = p;
  const n = nodes.get(p);
  if (n.dir) expand(p, !n.open); else { renderTree(); openFile(p); closeDrawer(); }
});
$('tree').addEventListener('contextmenu', (e) => {
  e.preventDefault();
  const row = e.target.closest('.row');
  const p = row ? row.dataset.path : '/';
  selected = p;
  renderTree();
  treeMenu(p, e.clientX, e.clientY);
});
function treeMenu(p, x, y) {
  const n = nodes.get(p);
  const dir = n.dir ? p : parentOf(p);
  const isApp = n.dir && isProjectDir(p);
  const items = [
    ['New File…', () => newFile(dir)],
    ['New Folder…', () => newFolder(dir)],
    ['Upload Files…', () => pickUpload(dir)],
    '-',
  ];
  const target = async () => { const x = await projectAt(p); if (x) { project = x; renderProject(); } return x; };
  if (isApp) items.push(['▶ Run App', async () => { if (await target()) run(); }], ['Build App (check)', async () => { if (await target()) build(); }],
    ['Install on Cardputer', async () => { if (await target()) installApp(); }], '-');
  if (!n.dir) items.push(['Open', () => openFile(p)], ['Download', () => download(p)]);
  if (p !== '/') {
    items.push(['Rename…', () => renamePath(p), 'F2'], ['Copy Path', () => navigator.clipboard.writeText(p)], '-');
    if (isApp) items.push(['Delete App…', () => deleteProject(p), '', true]);
    else items.push(['Delete', () => deletePath(p), 'Del', true]);
  }
  items.push('-', ['Refresh', () => refreshDir(dir)]);
  ctxMenu(items, x, y);
}

function ctxMenu(items, x, y) {
  const m = $('ctxmenu');
  m.innerHTML = '';
  for (const it of items) {
    if (it === '-') { m.append(el('div', 'ctxsep')); continue; }
    const [label, fn, key, danger] = it;
    const d = el('div', 'ctx' + (danger ? ' danger' : ''));
    d.append(el('span', null, label));
    if (key) d.append(el('span', 'k', key));
    d.onclick = () => { m.hidden = true; fn(); };
    m.append(d);
  }
  m.hidden = false;
  const r = m.getBoundingClientRect();
  m.style.left = Math.max(4, Math.min(x, innerWidth - r.width - 4)) + 'px';
  m.style.top = Math.max(4, Math.min(y, innerHeight - r.height - 4)) + 'px';
}
document.addEventListener('pointerdown', (e) => { if (!e.target.closest('#ctxmenu')) $('ctxmenu').hidden = true; });

async function newFile(dir) {
  if (isSystem(dir) && !(await guardRO(dir, 'Add a file to'))) return;
  const name = await ask('New File', `in ${dir}  (end with / for a folder)`, '');
  if (!name) return;
  const p = join(dir, name.replace(/^\/+/, '').replace(/\/+$/, ''));
  try {
    if (name.endsWith('/')) await fsMkdir(p); else await fsWrite(p, '');
    for (let d = parentOf(p); ; d = parentOf(d)) { const n = nodes.get(d); if (n) { n.open = true; await loadDir(d); } if (d === dir || d === '/') break; }
    await expand(dir, true);
    selected = p;
    renderTree();
    if (!name.endsWith('/')) openFile(p);
    if (baseName(p) === APP_JSON) await refreshProjects();
  } catch (e) { line(e.message, 'err'); }
}
async function newFolder(dir) {
  if (isSystem(dir) && !(await guardRO(dir, 'Add a folder to'))) return;
  const name = await ask('New Folder', `in ${dir}`, '');
  if (!name) return;
  try { await fsMkdir(join(dir, name)); await loadDir(dir); await expand(dir, true); } catch (e) { line(e.message, 'err'); }
}
async function renamePath(p) {
  if (!(await guardRO(p, 'Rename'))) return;
  const name = await ask('Rename', p, baseName(p));
  if (!name || name === baseName(p)) return;
  const to = join(parentOf(p), name);
  try {
    await fsMove(p, to);
    for (const t of tabs) if (t.path === p || t.path.startsWith(p + '/')) t.path = to + t.path.slice(p.length);
    await loadDir(parentOf(p));
    selected = to;
    renderTree(); renderTabs();
    await refreshProjects();
  } catch (e) { line(e.message, 'err'); }
}
async function deletePath(p) {
  const n = nodes.get(p);
  if (locked(p)) { if (!(await guardRO(p, 'Delete'))) return; }
  else if (!(await confirmDlg('Delete', `Delete ${n.dir ? 'folder' : 'file'} "${p}"${n.dir ? ' and everything in it' : ''}? This cannot be undone.`))) return;
  try {
    await fsDelete(p, n.dir);
    if (p === TUT) await fsWrite(TUT_MARK, JSON.stringify({ off: true })).catch(() => {});
    for (const t of [...tabs]) if (t.path === p || t.path.startsWith(p + '/')) { t.dirty = false; await closeTab(t); }
    await loadDir(parentOf(p));
    selected = parentOf(p);
    renderTree();
    await refreshProjects();
    line(`deleted ${p}`, 'dim');
  } catch (e) { line(e.message, 'err'); }
}
async function download(p) {
  const b = await (await api(fsUrl(p))).blob();
  const a = el('a');
  a.href = URL.createObjectURL(b);
  a.download = baseName(p);
  a.click();
  setTimeout(() => URL.revokeObjectURL(a.href), 2000);
}

/* ---- uploads: drag & drop from the computer, picker, and moves inside the tree ---- */

async function uploadFiles(dir, files) {
  showPanel('output');
  const roHit = isSystem(dir) ? dir : (files.find(({ rel }) => isSystem(join(dir, rel))) || {}).rel;
  if (roHit && !(await guardRO(isSystem(dir) ? dir : join(dir, roHit), 'Upload into'))) return;
  for (const { file, rel } of files) {
    const p = join(dir, rel);
    const t0 = performance.now();
    try {
      await fsWrite(p, file);
      line(`uploaded ${p} (${fmtSize(file.size)}, ${Math.round(performance.now() - t0)} ms)`, 'ok');
    } catch (e) { line(e.message, 'err'); }
  }
  await loadDir(dir);
  const n = nodes.get(dir);
  if (n) n.open = true;
  for (const d of new Set(files.map(({ rel }) => parentOf(join(dir, rel))))) if (nodes.get(d) && d !== dir) await loadDir(d);
  renderTree();
  await refreshProjects();
}
async function entriesToFiles(items) {
  const out = [];
  const readEntry = (entry, prefix) => new Promise((res) => {
    if (entry.isFile) entry.file((f) => { out.push({ file: f, rel: prefix + f.name }); res(); }, () => res());
    else if (entry.isDirectory) {
      const r = entry.createReader();
      const all = [];
      const more = () => r.readEntries(async (batch) => {
        if (!batch.length) { for (const e of all) await readEntry(e, prefix + entry.name + '/'); res(); }
        else { all.push(...batch); more(); }
      }, () => res());
      more();
    } else res();
  });
  const entries = [...items].map((i) => i.webkitGetAsEntry && i.webkitGetAsEntry()).filter(Boolean);
  for (const e of entries) await readEntry(e, '');
  return out;
}
function dropDir(target) {
  const row = target.closest && target.closest('#tree .row');
  if (!row) return '/';
  const n = nodes.get(row.dataset.path);
  return n.dir ? n.path : parentOf(n.path);
}
let dragPath = null;
$('tree').addEventListener('dragstart', (e) => {
  const row = e.target.closest('.row');
  dragPath = row ? row.dataset.path : null;
  e.dataTransfer.setData('text/plain', dragPath || '');
});
$('tree').addEventListener('dragend', () => { dragPath = null; });
$('sidebar').addEventListener('dragover', (e) => {
  e.preventDefault();
  for (const r of document.querySelectorAll('#tree .row.drop')) r.classList.remove('drop');
  const d = dropDir(e.target);
  const row = document.querySelector(`#tree .row[data-path="${CSS.escape(d)}"]`);
  if (row) row.classList.add('drop');
  if (!dragPath) { $('dropmask').hidden = false; $('droptarget').textContent = d; }
});
$('sidebar').addEventListener('dragleave', (e) => {
  if (!e.relatedTarget || !$('sidebar').contains(e.relatedTarget)) {
    $('dropmask').hidden = true;
    for (const r of document.querySelectorAll('#tree .row.drop')) r.classList.remove('drop');
  }
});
$('sidebar').addEventListener('drop', async (e) => {
  e.preventDefault();
  $('dropmask').hidden = true;
  for (const r of document.querySelectorAll('#tree .row.drop')) r.classList.remove('drop');
  const dir = dropDir(e.target);
  if (dragPath) {                                // move inside the SD card
    const from = dragPath;
    dragPath = null;
    const to = join(dir, baseName(from));
    if (to === from || dir.startsWith(from + '/') || parentOf(from) === dir) return;
    if ((locked(from) || isSystem(to)) && !(await guardRO(locked(from) ? from : to, 'Move'))) return;
    if (to === from || dir.startsWith(from + '/') || parentOf(from) === dir) return;
    if (!(await modal({ title: 'Move', body: `Move ${from} to ${dir}?`, ok: 'Move' }))) return;
    try {
      await fsMove(from, to);
      for (const t of tabs) if (t.path === from || t.path.startsWith(from + '/')) t.path = to + t.path.slice(from.length);
      await loadDir(parentOf(from)); await loadDir(dir); renderTree(); renderTabs(); await refreshProjects();
    } catch (err) { line(err.message, 'err'); }
    return;
  }
  const files = e.dataTransfer.items && e.dataTransfer.items.length && e.dataTransfer.items[0].webkitGetAsEntry
    ? await entriesToFiles(e.dataTransfer.items)
    : [...e.dataTransfer.files].map((f) => ({ file: f, rel: f.name }));
  if (files.length) uploadFiles(dir, files);
});
function pickUpload(dir) {
  const inp = $('filepick');
  inp.value = '';
  inp.onchange = () => uploadFiles(dir, [...inp.files].map((f) => ({ file: f, rel: f.name })));
  inp.click();
}
$('newfile').onclick = () => newFile(selectedDir());
$('newfolder').onclick = () => newFolder(selectedDir());
$('uploadbtn').onclick = () => pickUpload(selectedDir());
$('refresh').onclick = () => refreshAll();
$('collapse').onclick = () => collapseAll();
function selectedDir() {
  const n = selected && nodes.get(selected);
  return !n ? '/' : n.dir ? n.path : parentOf(n.path);
}

/* ================= projects =================
 * A project is a folder with an app.json, anywhere on the SD card:
 *   { "name": "Snake Game", "id": "snake", "main": "main.c", "icon": "icon.png" }
 *   name  shown in the WebIDE and on the Cardputer's Apps screen
 *   id    the installed file, CardputerIDE/apps/<id>.wasm or .py (letters, numbers, _ -)
 *   main  the start file: .c builds every .c / .h under the folder (sub-folders too, not
 *         nested projects); .py starts there and imports from its folder
 *   icon  optional picture for the Apps screen (icon.png next to app.json is used too)
 * Build / Run / Install act on the project of the open file; a file outside any project
 * (an SDK header, settings.json) keeps the last one. */
const APP_JSON = 'app.json';
const TUT = `${SRC}/tutorials`;           // the tutorials: src/tutorials/<lesson>/
const projCache = new Map();              // folder -> project, or null (no app.json there)
let project = null;                       // the target of Build / Run / Install
let fileProject;                          // the open file's project (null: none)
const slugId = (s) => String(s).toLowerCase().replace(/[^a-z0-9_-]+/g, '_').replace(/^_+|_+$/g, '').slice(0, 32);
const changedKey = (id) => 'cide.changed:' + id;   // "changed since it was installed"
const isChanged = (id) => localStorage.getItem(changedKey(id)) === '1';
const isProjectDir = (dir) => (nodes.get(dir)?.children || []).includes(join(dir, APP_JSON));
const isBuilt = (p) => !!p && ['wasm', 'py', 'elf'].some((x) => (nodes.get(APPS)?.children || []).includes(`${APPS}/${p.id}.${x}`));

async function readProject(dir) {
  let j = {}, error = '';
  try {
    j = JSON.parse(await fsRead(join(dir, APP_JSON)));
    if (!j || typeof j !== 'object' || Array.isArray(j)) { j = {}; error = 'app.json: not a JSON object'; }
  } catch (e) { error = `app.json: ${e.message}`; }
  const id = NAME_RE.test(j.id || '') ? j.id : slugId(j.name || '') || slugId(baseName(dir)) || 'app';
  if (j.id && !NAME_RE.test(j.id)) error ||= `app.json: "id" takes 1-32 letters, numbers, _ or - (using "${id}")`;
  let main = typeof j.main === 'string' ? j.main.trim().replace(/^\.?\//, '') : '';
  if (!main) {
    if (!nodes.get(dir)?.children) await loadDir(dir);
    const names = dirNames(dir) || [];
    main = names.includes('main.c') ? 'main.c' : names.find((n) => n.endsWith('.c')) || (names.includes('main.py') ? 'main.py' : 'main.c');
  }
  const icon = typeof j.icon === 'string' && j.icon.trim() ? join(dir, j.icon.trim().replace(/^\.?\//, '')) : null;
  return { dir, id, name: String(j.name || id).slice(0, 64), main: join(dir, main), lang: /\.py$/i.test(main) ? 'py' : 'c', icon, error };
}
// the project whose app.json is in dir, or null
async function projectAt(dir) {
  if (projCache.has(dir)) return projCache.get(dir);
  const n = nodes.get(dir);
  if (n && !n.dir) return null;
  if (n && !n.children) await loadDir(dir);
  let has;
  if (n) has = isProjectDir(dir);
  else { try { await fsRead(join(dir, APP_JSON)); has = true; } catch { return null; } }   // not in the tree yet
  const p = has ? await readProject(dir) : null;
  if (n) projCache.set(dir, p);
  return p;
}
// the nearest app.json above a file
async function projectOf(path) {
  for (let d = parentOf(path); ; d = parentOf(d)) {
    const p = await projectAt(d);
    if (p) return p;
    if (d === '/') return null;
  }
}
// what is known already (no SD card access): for tab labels
function cachedProjectOf(path) {
  for (let d = parentOf(path); ; d = parentOf(d)) {
    const p = projCache.get(d);
    if (p) return p;
    if (d === '/') return null;
  }
}
function forgetProjects(prefix = '/') {
  for (const k of [...projCache.keys()]) if (k === prefix || k.startsWith(prefix === '/' ? '/' : prefix + '/')) projCache.delete(k);
}
// the open file decides the target; outside a project the last one stays
async function syncProject() {
  const t = activeTab();
  fileProject = t && t.path.startsWith('/') && !t.sdk ? await projectOf(t.path) : null;
  if (fileProject) project = fileProject;
  else if (project) project = (await projectAt(project.dir)) || null;
  if (project) localStorage.setItem('cide.project', project.dir);
  renderProject();
  if (project && project.error && fileProject === project) setRun(project.error, 'warn');
}
async function refreshProjects() {
  forgetProjects();
  if (nodes.get(APPS)?.children) await loadDir(APPS);
  await syncProject();
  renderTree();
}
function renderProject() {
  const b = $('projbtn');
  b.innerHTML = '';
  if (project) {
    b.append(el('span', 'pname', project.name));
    if (!/\((C|Python)\)$/.test(project.name)) b.append(el('span', 'plang', project.lang === 'py' ? 'Python' : 'C'));
    if (isBuilt(project)) b.append(el('span', 'pinst' + (isChanged(project.id) ? ' stale' : ''), isChanged(project.id) ? '↻' : '✓'));
    b.title = `Build, Run and Install act on this project\n${project.dir.slice(1)}/${APP_JSON}` +
      (fileProject === project ? '' : '\n(the open file is not in a project: the last one stays)');
  } else {
    b.append(el('span', 'pname dim', 'No project'));
    b.title = 'Open a file of a project (a folder with an app.json), or make one: New App…';
  }
  b.classList.toggle('outside', !!project && fileProject !== project);
  const s = $('sb-app');
  const t = activeTab();
  if (!t) { s.textContent = ''; s.title = ''; return; }
  s.classList.toggle('dim', !fileProject);
  s.textContent = fileProject ? `▣ ${fileProject.name}` : '▢ not in a project';
  s.title = fileProject ? `${baseName(t.path)} belongs to ${fileProject.name}  (${fileProject.dir.slice(1)})`
    : `${baseName(t.path)} is in no project${project ? `: Build and Run use ${project.name}` : ''}`;
}
function projectMenu(x, y) {
  const p = project;
  const items = [];
  if (p) {
    items.push(['▶ Run', () => run(), 'F5'], ['Build (check)', () => build(), '⌘B'],
      [isBuilt(p) ? 'Install on Cardputer again' : 'Install on Cardputer', () => installApp()]);
    if (isBuilt(p)) items.push(['Remove from Cardputer', () => uninstallApp()]);
    items.push('-', ['Open app.json', () => openFile(join(p.dir, APP_JSON))], ['Open Start File', () => openFile(p.main)],
      ['Reveal in Explorer', () => { showView('explorer'); expand(p.dir, true); revealInTree(join(p.dir, APP_JSON)); }], '-');
  }
  items.push(['Go to Project…', () => openPalette('@')], ['New App…', () => newApp()]);
  ctxMenu(items, x, y);
}
$('projbtn').onclick = (e) => { e.stopPropagation(); const r = $('projbtn').getBoundingClientRect(); projectMenu(r.left, r.bottom + 2); };
$('install').onclick = () => installApp();

// every app.json on the SD card (for Go to Project…)
async function findProjects() {
  const out = [];
  const skip = new Set([APPS, '/CardputerIDE/ide', '/CardputerIDE/.run']);
  const walk = async (d, depth) => {
    if (depth > 6 || skip.has(d)) return;
    if (!nodes.get(d)?.children) await loadDir(d);
    if (isProjectDir(d)) { const p = await projectAt(d); if (p) out.push(p); }
    for (const c of nodes.get(d)?.children || []) if (nodes.get(c).dir && !baseName(c).startsWith('.')) await walk(c, depth + 1);
  };
  await walk('/', 0);
  return out;
}

/* tutorials: bundled from web/tutorials, written to src/tutorials on first open.
   /CardputerIDE/.tutorials remembers the version written, and "off" once the user
   deletes the folder (so it is not created again). */
const TUT_MARK = '/CardputerIDE/.tutorials';
async function readTutMark() {
  try { return JSON.parse(await fsRead(TUT_MARK)); } catch { return null; }
}
async function writeTutorials() {
  const files = Object.entries(TUTORIALS.files);
  let n = 0;
  for (const [rel, text] of files) {
    await fsWrite(`${TUT}/${rel}`, text);
    setRun(`tutorials: ${++n}/${files.length}`);
  }
  await fsWrite(TUT_MARK, JSON.stringify({ version: TUTORIALS.version }));
  for (const t of tabs) if (t.path.startsWith(TUT + '/') && !t.dirty && TUTORIALS.files[t.path.slice(TUT.length + 1)] !== undefined) {
    syncTab(t, TUTORIALS.files[t.path.slice(TUT.length + 1)]);
  }
  await loadDir(SRC);
  if (nodes.get(TUT)) await loadDir(TUT);
  renderTree();
  setRun('');
}
// on start: create them when missing; say so when the bundled set is newer
async function ensureTutorials() {
  const mark = await readTutMark();
  if (mark && mark.off) return false;
  if (!nodes.get(TUT)) {
    line('creating the tutorials in src/tutorials…', 'dim');
    await writeTutorials();
    line(`tutorials: ${Object.keys(TUTORIALS.files).length} files in ${TUT} (C and Python, same lessons)`, 'dim');
    return true;
  }
  if (!mark || mark.version !== TUTORIALS.version) {
    line('newer tutorials are available: run "Tutorials: Restore Originals" to get them (replaces your changes to tutorial files)', 'warn');
  }
  return false;
}
async function restoreTutorials() {
  if (!(await confirmDlg('Restore Tutorials', `Write the original tutorials to ${TUT}? Your changes to the tutorial files are replaced; files you added stay.`, 'Restore'))) return;
  const dirty = tabs.filter((t) => t.dirty && t.path.startsWith(TUT + '/'));
  for (const t of dirty) { t.dirty = false; localStorage.removeItem('cide.draft:' + t.path); }
  try {
    await writeTutorials();
    renderTabs();
    await refreshProjects();
    line('tutorials restored', 'ok');
  } catch (e) { line(e.message, 'err'); }
}

// Once: an app.json for every app folder made before projects (src/<app>, the tutorials).
const PROJ_MARK = '/CardputerIDE/ide/.projects';
async function migrateProjects() {
  try { await fsRead(PROJ_MARK); return; } catch { /* not done yet */ }
  let n = 0;
  const scan = async (parent) => {
    await loadDir(parent);
    for (const p of nodes.get(parent)?.children || []) {
      const c = nodes.get(p);
      if (!c.dir || p === TUT) continue;
      await loadDir(p);
      const files = (c.children || []).map(baseName);
      if (files.includes(APP_JSON) || !files.some((f) => f === 'main.py' || f.endsWith('.c'))) continue;
      const bundled = parent === TUT ? TUTORIALS.files[`${c.name}/${APP_JSON}`] : null;
      const main = files.includes('main.c') ? 'main.c' : files.find((f) => f.endsWith('.c')) || 'main.py';
      const id = NAME_RE.test(c.name) ? c.name : slugId(c.name) || 'app';
      await fsWrite(join(p, APP_JSON), bundled || `${JSON.stringify({ name: c.name, id, main }, null, 2)}\n`);
      await loadDir(p);
      n++;
    }
  };
  if (nodes.get(SRC)) await scan(SRC);
  if (nodes.get(TUT)) await scan(TUT);
  await fsWrite(PROJ_MARK, 'app.json added to the app folders\n');
  if (n) line(`projects: added an app.json to ${n} app folder(s). An app is now any folder with an app.json (name, id, start file).`, 'dim');
}

const APP_FILE = { c: 'main.c', py: 'main.py' };
async function newApp() {
  const f = el('div');
  const n = el('input'); n.placeholder = 'Snake Game';
  const idIn = el('input'); idIn.placeholder = 'snake_game';
  n.oninput = () => { if (!idIn.dataset.own) idIn.value = slugId(n.value); };
  idIn.oninput = () => { idIn.dataset.own = '1'; };
  const lang = el('select'); for (const [v, t] of [['c', 'C (compiled in the browser)'], ['py', 'Python (MicroPython)']]) lang.add(new Option(t, v));
  const tpl = el('select'); for (const t of ['hello', 'blink', 'empty']) tpl.add(new Option(t, t));
  const where = el('input'); where.value = SRC;
  f.append(el('label', null, 'Name (shown on the Cardputer, whose font has A-Z only)'), n,
    el('label', null, 'ID (the folder and the installed file: letters, numbers, _ and -)'), idIn,
    el('label', null, 'Language'), lang, el('label', null, 'Template'), tpl, el('label', null, 'In the folder'), where);
  if (!(await modal({ title: 'New App', body: f, ok: 'Create' }))) return;
  const id = idIn.value.trim() || slugId(n.value);
  const name = n.value.trim() || id;
  const base = (where.value.trim() || SRC).replace(/\/+$/, '') || '/';
  if (!NAME_RE.test(id)) { await modal({ title: 'New App', body: 'The ID takes 1-32 letters, numbers, _ or -.', cancel: false }); return; }
  if (!base.startsWith('/')) { await modal({ title: 'New App', body: 'The folder starts with / (the SD card), like /CardputerIDE/src.', cancel: false }); return; }
  const dir = join(base, id);
  try { await fsList(dir); await modal({ title: 'New App', body: `${dir.slice(1)} is there already.`, cancel: false }); return; } catch { /* free */ }
  const py = lang.value === 'py';
  const T = py ? PY_TEMPLATES : TEMPLATES;
  const main = join(dir, APP_FILE[lang.value]);
  try {
    await fsWrite(main, T[tpl.value] || T.hello);
    await fsWrite(join(dir, APP_JSON), `${JSON.stringify({ name, id, main: APP_FILE[lang.value] }, null, 2)}\n`);
    for (let d = base; ; d = parentOf(d)) { if (nodes.get(d)) { await loadDir(d); break; } if (d === '/') break; }
    forgetProjects(dir);
    await revealInTree(main);
    await openFile(main);
    line(`created ${name} in ${dir.slice(1)} (${py ? 'Python' : 'C'}, ${tpl.value})`, 'dim');
  } catch (e) { line(e.message, 'err'); }
}

async function deleteProject(dir) {
  const p = await projectAt(dir);
  if (!p) return;
  if (!(await confirmDlg('Delete App', `Delete the app "${p.name}"?\n\nThis removes the folder ${dir.slice(1)} with everything in it. This cannot be undone.`))) return;
  const alsoDevice = isBuilt(p) && (await confirmDlg('Delete App', `"${p.name}" is also installed on the Cardputer. Remove it from the Cardputer too?`));
  for (const t of [...tabs]) if (t.path.startsWith(dir + '/')) { t.dirty = false; await closeTab(t); }
  try { await fsDelete(dir, true); } catch (e) { line(e.message, 'err'); }
  if (alsoDevice) await removeInstalled(p.id);
  localStorage.removeItem(changedKey(p.id));
  line(`deleted app ${p.name}`, 'dim');
  if (project && project.dir === dir) project = null;
  await loadDir(parentOf(dir));
  await refreshProjects();
}

/* ================= code navigation =================
 * Hover info, go to definition (F12, Ctrl/Cmd+click, Vim gd; Alt+Left goes back) and
 * missing #include hints. The index is built in the browser from the SDK headers and
 * Python module stubs inside toolchain.bin, plus the app's own files; the Cardputer
 * is only asked for app files that are not open. SDK files open as read-only tabs
 * named "sdk:<header>". */
const SDK_TAB = 'sdk:';
const sdkShort = (p) => p.replace(/^\/cide\/include\/|^\/usr\/include\/|^\/cide\/python\/|^\/cide\/pylib\//, '');
let sdkIndexP = null;
const pyLibs = new Map();                       // Python libraries the IDE bundles: name -> source
function sdkIndex() {
  if (!sdkIndexP) {
    sdkIndexP = (async () => {
      if (!(await compilerReady)) return null;
      const r = await askWorker({ type: 'sources' });
      if (!r.files) return null;
      const files = new Map(Object.entries(r.files));
      const c = new Map(), py = new Map();
      for (const [p, text] of files) {
        if (p.endsWith('.h')) {
          const inc = p.startsWith('/usr/include/') ? `<${sdkShort(p)}>` : `"${sdkShort(p)}"`;
          for (const s of scanC(text).symbols) {
            if (!c.has(s.name)) c.set(s.name, []);
            c.get(s.name).push({ ...s, path: p, inc, sdk: !p.startsWith('/usr/') });
          }
        } else {
          const mod = sdkShort(p).replace(/\.pyi?$/, '');
          if (p.startsWith('/cide/pylib/')) pyLibs.set(mod, text);
          const r2 = scanPy(text);
          py.set(mod, { doc: r2.doc, path: p, symbols: r2.symbols.map((s) => ({ ...s, path: p, module: mod })) });
        }
      }
      // SDK headers before the C library, so "printf" and "gpio_config" both land well
      for (const list of c.values()) list.sort((a, b) => b.sdk - a.sdk);
      return { files, c, py };
    })();
  }
  return sdkIndexP;
}
// text of a file for the index: the open editor's text, else what was read before, else the SD card
async function navText(path) {
  const open = tabs.find((x) => x.path === path && x.kind === 'text');
  if (open) return tabText(open);
  if (!liveFiles.has(path)) liveFiles.set(path, await fsRead(path).catch(() => null));
  return liveFiles.get(path);
}
// symbols of the app's own files (the file being edited first)
async function appSymbols(path, lang) {
  const dir = parentOf(path);
  if (!nodes.get(dir)?.children) await loadDir(dir);
  const names = (dirNames(dir) || []).filter((n) => (lang === 'c' ? /\.(c|h)$/ : /\.py$/).test(n));
  const order = [path, ...names.map((n) => `${dir}/${n}`).filter((p) => p !== path)];
  const out = [];
  for (const p of order) {
    const text = await navText(p);
    if (text == null) continue;
    const r = lang === 'c' ? scanC(text) : scanPy(text);
    for (const s of r.symbols) out.push({ ...s, path: p, module: lang === 'py' ? baseName(p).replace(/\.py$/, '') : undefined });
  }
  return out;
}

// the identifier at pos and what is written right before it ("gpio." / "cfg." / "->")
function wordAt(state, pos) {
  const w = state.wordAt(pos);
  if (!w) return null;
  const name = state.sliceDoc(w.from, w.to);
  if (!/^[A-Za-z_]\w*$/.test(name)) return null;
  const lineObj = state.doc.lineAt(w.from);
  const before = state.sliceDoc(lineObj.from, w.from);
  return { name, from: w.from, to: w.to, before, line: lineObj.text, lineNo: lineObj.number };
}

async function findC(path, text, w) {
  const idx = await sdkIndex();
  // #include "x.h" / <x.h> on this line: the file itself
  const inc = /^\s*#\s*include\s*([<"])([^>"]+)[>"]/.exec(w.line);
  if (inc) {
    const local = `${parentOf(path)}/${inc[2]}`;
    if (inc[1] === '"' && (dirNames(parentOf(path)) || []).includes(inc[2])) return [{ name: inc[2], kind: 'file', sig: `#include "${inc[2]}"`, doc: 'a file of this app', path: local, line: 1 }];
    for (const pre of ['/cide/include/', '/usr/include/']) {
      if (idx && idx.files.has(pre + inc[2])) {
        const first = scanC(idx.files.get(pre + inc[2]));
        const head = (/^\s*\/\*([^]*?)\*\//.exec(idx.files.get(pre + inc[2])) || [])[1] || '';
        return [{ name: inc[2], kind: 'file', sig: `#include ${inc[1]}${inc[2]}${inc[1] === '<' ? '>' : '"'}`, doc: cleanComment('/*' + head + '*/') || `${first.symbols.length} declarations`, path: pre + inc[2], line: 1 }];
      }
    }
    return [];
  }
  const member = /(\.|->)\s*$/.test(w.before);
  const mine = (await appSymbols(path, 'c')).filter((s) => s.name === w.name);
  const sdk = idx ? (idx.c.get(w.name) || []) : [];
  let all = [...mine, ...sdk];
  if (member) { const f = all.filter((s) => s.kind === 'field'); if (f.length) all = f; }
  else all = all.filter((s) => s.kind !== 'field');
  return all;
}

// Python: imports of a file -> { modules: {alias: module}, names: {alias: [module, name]} }
function pyImports(text) {
  const modules = {}, names = {};
  for (const l of text.split('\n')) {
    const s = l.replace(/#.*/, '');
    let m = /^\s*import\s+(.+)$/.exec(s);
    if (m) for (const part of m[1].split(',')) { const [mod, , alias] = part.trim().split(/\s+/); if (mod) modules[alias || mod.split('.')[0]] = mod; }
    m = /^\s*from\s+([\w.]+)\s+import\s+\(?([^)]+)\)?/.exec(s);
    if (m) for (const part of m[2].split(',')) { const [nm, , alias] = part.trim().split(/\s+/); if (nm && nm !== '*') names[alias || nm] = [m[1], nm]; }
  }
  return { modules, names };
}
async function findPy(path, text, w) {
  const idx = await sdkIndex();
  const imp = pyImports(text);
  const local = await appSymbols(path, 'py');
  const appMods = new Set((dirNames(parentOf(path)) || []).filter((n) => n.endsWith('.py')).map((n) => n.slice(0, -3)));
  const modSyms = (mod) => (appMods.has(mod) ? local.filter((s) => s.module === mod) : idx && idx.py.has(mod) ? idx.py.get(mod).symbols : []);
  const modDoc = (mod) => {
    if (idx && idx.py.has(mod)) { const m = idx.py.get(mod); return [{ name: mod, kind: 'module', sig: `module ${mod}`, doc: m.doc, path: m.path, line: 1 }]; }
    if (appMods.has(mod)) return [{ name: mod, kind: 'module', sig: `module ${mod}`, doc: 'a module of this app', path: `${parentOf(path)}/${mod}.py`, line: 1 }];
    return [];
  };
  // a class: "Pin" (from machine import Pin) or "machine.Pin" -> [module, class]
  const classOf = (expr) => {
    const parts = expr.split('.');
    if (parts.length === 1 && imp.names[parts[0]]) return imp.names[parts[0]];
    if (parts.length === 2 && imp.modules[parts[0]]) return [imp.modules[parts[0]], parts[1]];
    if (parts.length === 1 && local.some((s) => s.kind === 'class' && s.name === parts[0])) return [baseName(path).replace(/\.py$/, ''), parts[0]];
    return null;
  };
  const members = (mod, cls) => modSyms(mod).filter((s) => s.owner === cls && s.name === w.name);
  // "import machine" / "from machine import Pin": the module or the imported name
  const im = /^\s*(?:from\s+([\w.]+)\s+import\b|import\b)/.exec(w.line);
  if (im) {
    if (imp.modules[w.name] || (im[1] && im[1] === w.name) || (!im[1] && /^\s*import\b/.test(w.line) && (idx?.py.has(w.name) || appMods.has(w.name)))) return modDoc(imp.modules[w.name] || w.name);
    if (im[1]) { const s = modSyms(im[1]).filter((x) => !x.owner && x.name === w.name); if (s.length) return s; }
  }
  const q = /([A-Za-z_][\w.]*)\.\s*$/.exec(w.before);
  if (q) {
    const chain = q[1];
    const head = chain.split('.')[0];
    if (imp.modules[head] && chain === head) {                      // cp.read_key
      return modSyms(imp.modules[head]).filter((s) => !s.owner && s.name === w.name);
    }
    let c = classOf(chain);                                          // Pin.IN, machine.Pin.IN
    if (!c && chain === head) {                                      // button.value(): button = Pin(...)
      const re = new RegExp(`^\\s*(?:self\\.)?${head}\\s*=\\s*([A-Za-z_][\\w.]*)\\s*\\(`, 'gm');
      let m, last = null;
      while ((m = re.exec(text))) last = m[1];
      if (last) c = classOf(last);
    }
    if (c) { const r = members(c[0], c[1]); if (r.length) return r; }
    // a member nobody else has: the one class that has it
    const all = [...(idx ? [...idx.py.values()].flatMap((m) => m.symbols) : []), ...local].filter((s) => s.owner && s.name === w.name);
    return new Set(all.map((s) => s.owner)).size === 1 ? all : [];
  }
  if (imp.names[w.name]) { const [mod, nm] = imp.names[w.name]; const r = modSyms(mod).filter((s) => !s.owner && s.name === nm); if (r.length) return r; }
  if (imp.modules[w.name]) return modDoc(imp.modules[w.name]);
  if (Object.values(imp.modules).includes(w.name)) return modDoc(w.name);    // "cardputer" with "import cardputer as cp"
  return local.filter((s) => !s.owner && s.name === w.name && s.path === path).concat(local.filter((s) => !s.owner && s.name === w.name && s.path !== path));
}
/* Local variables and parameters: the nearest declaration above the cursor, inside the
 * function the cursor is in (a C function starts at a line in column 0 that has "(";
 * a Python one at a "def"). */
const reEsc = (x) => x.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
function localDecl(text, lineNo, name, lang) {
  const L = text.split('\n');
  const n = reEsc(name);
  const C_DECL = new RegExp(`^\\s*(?:(?:const|static|volatile|unsigned|signed|struct|enum|union|register)\\s+)*([A-Za-z_]\\w*)(?:\\s*\\*)*\\s+(?:[^;=(]*?,\\s*)?\\**\\s*${n}\\s*(?:\\[[^\\]]*\\]\\s*)*(?:=|;|,)`);
  const C_FOR = new RegExp(`\\(\\s*(?:const\\s+|unsigned\\s+)*([A-Za-z_]\\w*)(?:\\s*\\*)*\\s+${n}\\s*[=;]`);
  const C_PARAM = new RegExp(`[(,]\\s*(?:const\\s+|struct\\s+|unsigned\\s+)*([A-Za-z_]\\w*)(?:\\s*\\*)*\\s+\\**${n}\\s*(?:\\[[^\\]]*\\])?\\s*[,)]`);
  const PY_SET = new RegExp(`^\\s*(?:global\\s+)?(?:[\\w\\s,]*,\\s*)?${n}\\s*(?:,[\\w\\s,]*)?(?::\\s*[^=]+)?=(?!=)`);
  const PY_FOR = new RegExp(`^\\s*for\\s+(?:[\\w\\s,]*,\\s*)?${n}\\b[\\w\\s,]*\\s+in\\b|\\bas\\s+${n}\\s*[:,)]`);
  const PY_PARAM = new RegExp(`^\\s*def\\s+\\w+\\s*\\((?:[^)]*[(,]\\s*)?\\*{0,2}${n}\\s*[:=,)]`);
  for (let k = Math.min(lineNo, L.length) - 1; k >= 0; k--) {
    const l = L[k];
    const code = lang === 'c' ? l.replace(/\/\/.*|\/\*.*?\*\//g, '') : l.replace(/#.*/, '');
    let m, kind = 'local';
    if (lang === 'c') {
      const head = /^[A-Za-z_].*\(/.test(l);                          // a function header: its parameters, then stop
      if (head) {
        m = C_PARAM.exec(code); kind = 'parameter';
        if (!m && code.includes('{')) { m = C_DECL.exec(code.slice(code.indexOf('{') + 1)); kind = 'local'; }   // "void f(void) { int x = 1;"
      }
      else if (!/^\s*(return|if|while|else|case|goto|#)/.test(code)) m = C_DECL.exec(code) || C_FOR.exec(code);
      if (m && !/^(return|else|goto|sizeof)$/.test(m[1])) return { name, kind, type: m[1], sig: code.trim().replace(/\s+/g, ' ').slice(0, 200), line: k + 1 };
      if (head || /^}/.test(l)) return null;
    } else {
      if (/^\s*def\b/.test(code)) {
        if (PY_PARAM.test(code)) return { name, kind: 'parameter', sig: code.trim().replace(/:\s*$/, ''), line: k + 1 };
        if (/^def\b/.test(code)) return null;
        continue;
      }
      if (PY_SET.test(code) || PY_FOR.test(code)) return { name, kind, sig: code.trim().slice(0, 200), line: k + 1, rhs: (/=\s*([A-Za-z_][\w.]*)\s*\(/.exec(code) || [])[1] };
    }
  }
  return null;
}
async function findSymbols(t, state, pos) {
  const w = wordAt(state, pos);
  if (!w || !t) return { w, syms: [] };
  const lang = t.lang;
  const text = state.doc.toString();
  let syms = lang === 'c' ? await findC(t.path, text, w) : lang === 'py' ? await findPy(t.path, text, w) : [];
  // a local variable / parameter (not a member after "." or "->", not on an #include / import line)
  if ((lang === 'c' || lang === 'py') && !/(\.|->)\s*$/.test(w.before) && !/^\s*(#\s*include|import|from)\b/.test(w.line) && !t.sdk) {
    const loc = localDecl(text, w.lineNo, w.name, lang);
    if (loc && loc.line !== w.lineNo || loc && syms.length === 0) {
      const extra = [];
      if (lang === 'c' && loc.type) {                                // what its type is
        const idx = await sdkIndex();
        const ty = [...(await appSymbols(t.path, 'c')), ...(idx ? idx.c.get(loc.type) || [] : [])].find((s) => s.name === loc.type && s.kind === 'type');
        if (ty) extra.push(ty);
      } else if (lang === 'py' && loc.rhs) {                         // x = Pin(...): the class
        const parts = loc.rhs.split('.');
        const cls = await findPy(t.path, text, { name: parts.pop(), before: parts.length ? parts.join('.') + '.' : '', line: '' });
        extra.push(...cls.filter((s) => s.kind === 'class' || s.kind === 'constructor').slice(0, 2));
      }
      syms = [{ ...loc, path: t.path, doc: loc.kind === 'parameter' ? 'parameter' : 'local variable' }, ...extra,
        ...syms.filter((s) => s.path !== t.path || s.line !== loc.line)];
    }
  }
  return { w, syms };
}

/* ---------- autocomplete (same index as hover and go to definition) ----------
 * C: SDK and C library names (picking one adds its #include when missing), the app's
 * own names, struct fields after "x." / "p->" (by x's type) and in "{ .field = …"
 * initializers, header names after #include. Python: module members after "mod.",
 * class members after "Cls." or "obj." (obj = Cls(...)), names after "from mod import",
 * module names after "import". CodeMirror's own Python completion adds locals,
 * builtins and keywords. */
const KIND_TYPE = { function: 'function', macro: 'constant', type: 'type', enum: 'enum', field: 'property', var: 'variable',
  method: 'method', constructor: 'class', class: 'class', const: 'constant', module: 'namespace', local: 'variable', parameter: 'variable' };
const C_WORDS = 'int char short long float double void unsigned signed const static volatile struct union enum typedef sizeof if else for while do switch case default break continue return goto bool true false NULL'.split(' ');
function symOption(s, extra = {}) {
  const sig = s.sig.split('\n')[0];
  return {
    label: s.name, type: KIND_TYPE[s.kind] || 'text',
    detail: s.kind === 'function' || s.kind === 'method' ? sig.replace(/^.*?\b\w+\s*(?=\()/, '').slice(0, 60) : s.kind === 'field' || s.kind === 'enum' ? (s.owner || '') : (s.inc || ''),
    info: () => { const d = el('div', 'cinfo'); d.append(el('pre', 'sig', s.sig)); if (s.doc) d.append(el('div', 'doc', s.doc)); return d; },
    boost: s.sdk ? 1 : s.path && !s.inc ? 2 : 0,
    ...extra,
  };
}
// the type a C variable was declared with (local, parameter or global of the app)
async function cVarType(t, text, lineNo, name) {
  const loc = localDecl(text, lineNo, name, 'c');
  if (loc && loc.type) return loc.type;
  const g = (await appSymbols(t.path, 'c')).find((s) => s.name === name && s.kind === 'var');
  if (g) return (g.sig.match(/[A-Za-z_]\w*/g) || []).find((w) => !/^(static|const|volatile|extern|struct|union|enum|unsigned|signed|register)$/.test(w)) || null;
  return null;
}
async function fieldsOf(t, type) {
  const idx = await sdkIndex();
  const all = [...(await appSymbols(t.path, 'c')), ...(idx ? [...idx.c.values()].flat() : [])];
  // typedef struct x {...} x_t: fields belong to the alias; "struct x" refers to it too
  const owners = new Set([type, ...all.filter((s) => s.kind === 'type' && s.sig.includes(`struct ${type}`) && s.name !== type).map((s) => s.name)]);
  return all.filter((s) => s.kind === 'field' && owners.has(s.owner));
}
async function completeC(ctx, t) {
  const text = ctx.state.doc.toString();
  const lineObj = ctx.state.doc.lineAt(ctx.pos);
  const before = ctx.state.sliceDoc(lineObj.from, ctx.pos);
  let m = /#\s*include\s*["<]([\w./-]*)$/.exec(before);
  if (m) {
    const idx = await sdkIndex();
    if (!idx) return null;
    const names = [...idx.files.keys()].filter((p) => p.endsWith('.h')).map((p) => sdkShort(p));
    return { from: ctx.pos - m[1].length, options: names.map((n) => ({ label: n, type: 'namespace' })), validFor: /^[\w./-]*$/ };
  }
  m = /([A-Za-z_]\w*)\s*(?:\[[^\]]*\])?\s*(\.|->)\s*(\w*)$/.exec(before);
  if (m) {                                                        // x.field / p->field
    const type = await cVarType(t, text, lineObj.number, m[1]);
    const fields = type ? await fieldsOf(t, type) : [];
    if (!fields.length) return null;
    return { from: ctx.pos - m[3].length, options: fields.map((s) => symOption(s)), validFor: /^\w*$/ };
  }
  m = /(?:^|[{,])\s*\.(\w*)$/.exec(before);
  if (m) {                                                        // { .field = ... } initializer
    const upto = text.slice(0, ctx.pos);
    const decl = [...upto.matchAll(/([A-Za-z_]\w*)\s+\**\s*[A-Za-z_]\w*\s*(?:\[[^\]]*\])?\s*=\s*\{[^{}]*$/g)].pop()
      || [...upto.matchAll(/\(\s*([A-Za-z_]\w*)\s*\)\s*\{[^{}]*$/g)].pop();          // (gpio_config_t){ .
    const fields = decl ? await fieldsOf(t, decl[1]) : [];
    if (!fields.length) return null;
    return { from: ctx.pos - m[1].length, options: fields.map((s) => symOption(s, { apply: `${s.name} = ` })), validFor: /^\w*$/ };
  }
  const w = ctx.matchBefore(/[A-Za-z_]\w*/);
  if (!w || (w.from === w.to && !ctx.explicit)) return null;
  if (/\/\/|\/\*/.test(before) && !/\*\//.test(before.slice(before.lastIndexOf('/*')))) return null;   // in a comment
  const idx = await sdkIndex();
  const seen = new Set();
  const opts = [];
  const add = (o) => { if (!seen.has(o.label)) { seen.add(o.label); opts.push(o); } };
  for (const s of await appSymbols(t.path, 'c')) if (s.kind !== 'field') add(symOption(s));
  const includes = new Set(scanC(text).includes.map((i) => i.name));
  if (idx) {
    for (const list of idx.c.values()) {
      const s = list.find((x) => x.kind !== 'field');
      if (!s || s.name.startsWith('_') || /^cide_/.test(s.name)) continue;
      const hdr = s.inc.slice(1, -1);
      add(symOption(s, includes.has(hdr) ? {} : {
        detail: `${s.inc}`,
        apply: (v, c, from, to) => { v.dispatch({ changes: { from, to, insert: s.name } }); insertInclude(v, s.inc); },
      }));
    }
  }
  for (const k of C_WORDS) add({ label: k, type: 'keyword' });
  const typed = ctx.state.sliceDoc(w.from, w.to);
  for (const id of new Set(text.match(/\b[A-Za-z_]\w{2,}\b/g) || [])) if (id !== typed) add({ label: id, type: 'text', boost: -1 });
  return { from: w.from, options: opts, validFor: /^\w*$/ };
}
async function completePy(ctx, t) {
  const text = ctx.state.doc.toString();
  const lineObj = ctx.state.doc.lineAt(ctx.pos);
  const before = ctx.state.sliceDoc(lineObj.from, ctx.pos);
  const idx = await sdkIndex();
  const appMods = new Set((dirNames(parentOf(t.path)) || []).filter((n) => n.endsWith('.py') && n !== baseName(t.path)).map((n) => n.slice(0, -3)));
  const modules = [...(idx ? idx.py.keys() : []), ...appMods];
  const modMembers = async (mod) => (appMods.has(mod) ? (await appSymbols(t.path, 'py')).filter((s) => s.module === mod) : idx?.py.get(mod)?.symbols || []).filter((s) => !s.owner && !s.name.startsWith('_'));
  let m = /^\s*(?:import|from)\s+(\w*)$/.exec(before);
  if (m) return { from: ctx.pos - m[1].length, options: modules.map((n) => ({ label: n, type: 'namespace', info: idx?.py.get(n)?.doc.split('\n')[0] })), validFor: /^\w*$/ };
  m = /^\s*from\s+([\w.]+)\s+import\s+(?:.*,\s*)?(\w*)$/.exec(before);
  if (m) return { from: ctx.pos - m[2].length, options: (await modMembers(m[1])).map((s) => symOption(s)), validFor: /^\w*$/ };
  m = /([A-Za-z_][\w.]*)\.(\w*)$/.exec(before);
  if (!m) return null;
  const imp = pyImports(text);
  const chain = m[1];
  let opts = [];
  if (imp.modules[chain] || (!chain.includes('.') && modules.includes(chain) && new RegExp(`^\\s*import\\s+.*\\b${chain}\\b`, 'm').test(text))) {
    opts = (await modMembers(imp.modules[chain] || chain)).map((s) => symOption(s));
  } else {
    // a class: Pin / machine.Pin, or a variable made by one: led = Pin(...)
    const classOf = (expr) => {
      const p = expr.split('.');
      if (p.length === 1 && imp.names[p[0]]) return imp.names[p[0]];
      if (p.length === 2 && imp.modules[p[0]]) return [imp.modules[p[0]], p[1]];
      return null;
    };
    let c = classOf(chain);
    if (!c && /^\w+$/.test(chain)) {
      const re = new RegExp(`^\\s*(?:self\\.)?${chain}\\s*=\\s*([A-Za-z_][\\w.]*)\\s*\\(`, 'gm');
      let r, last = null;
      while ((r = re.exec(text.slice(0, ctx.pos)))) last = r[1];
      if (last) c = classOf(last);
    }
    if (c) {
      const syms = appMods.has(c[0]) ? (await appSymbols(t.path, 'py')).filter((s) => s.module === c[0]) : idx?.py.get(c[0])?.symbols || [];
      opts = syms.filter((s) => s.owner === c[1] && !s.name.startsWith('_')).map((s) => symOption(s));
    }
  }
  if (!opts.length) return null;
  return { from: ctx.pos - m[2].length, options: opts, validFor: /^\w*$/ };
}
async function navComplete(ctx) {
  const t = activeTab();
  if (!t || t.kind !== 'text' || t.ro) return null;
  try {
    return t.lang === 'c' ? await completeC(ctx, t) : t.lang === 'py' ? await completePy(ctx, t) : null;
  } catch (e) { console.warn('complete', e); return null; }
}
const navCompleteExt = EditorState.languageData.of(() => [{ autocomplete: navComplete }]);

// <leader> h / K: the hover info for the word under the cursor, without the mouse
let infoBox = null;
function closeInfo() {
  if (!infoBox) return;
  infoBox.remove(); infoBox = null;
  document.removeEventListener('keydown', infoKey, true);
  document.removeEventListener('pointerdown', infoClick, true);
}
function infoKey(e) {
  if (['Shift', 'Control', 'Alt', 'Meta'].includes(e.key)) return;
  if (e.key === 'Escape' || e.key === 'q') { e.preventDefault(); e.stopPropagation(); }
  closeInfo();
}
function infoClick(e) { if (infoBox && !infoBox.contains(e.target)) closeInfo(); }
async function showInfoAtCursor() {
  closeInfo();
  const t = activeTab();
  if (!t || t.kind !== 'text' || (t.lang !== 'c' && t.lang !== 'py')) return;
  const { w, syms } = await findSymbols(t, view.state, view.state.selection.main.head);
  if (!w) { setRun('no word under the cursor'); return; }
  if (!syms.length) { setRun(`nothing known about ${w.name}`, 'warn'); return; }
  const at = view.coordsAtPos(w.from);
  if (!at) return;
  infoBox = el('div', 'infopop');
  infoBox.append(hoverDom(syms));
  document.body.append(infoBox);
  const r = infoBox.getBoundingClientRect();
  const edBottom = Math.min(window.innerHeight, view.dom.getBoundingClientRect().bottom);
  const below = at.bottom + 4 + r.height < edBottom || at.top - r.height - 4 < 0;
  infoBox.style.left = `${Math.max(4, Math.min(at.left, window.innerWidth - r.width - 8))}px`;
  infoBox.style.top = `${below ? at.bottom + 4 : Math.max(4, at.top - r.height - 4)}px`;
  setTimeout(() => {
    document.addEventListener('keydown', infoKey, true);
    document.addEventListener('pointerdown', infoClick, true);
  }, 0);
}
const shortPath = (p) => (p.startsWith('/cide/') || p.startsWith('/usr/') ? sdkShort(p) : p.startsWith(SRC + '/') ? p.slice(SRC.length + 1) : p);

function hoverDom(syms) {
  const box = el('div', 'hoverdoc');
  for (const s of syms.slice(0, 3)) {
    const item = el('div', 'hitem');
    item.append(el('pre', 'sig', s.sig));
    if (s.doc) item.append(el('div', 'doc', s.doc));
    const where = el('a', 'where', `${s.owner ? `${s.owner} · ` : ''}${shortPath(s.path)}:${s.line}`);
    where.title = 'Go to definition (F12, Ctrl/Cmd+click)';
    where.onmousedown = (e) => { e.preventDefault(); gotoSymbol(s); };
    item.append(where);
    box.append(item);
  }
  if (syms.length > 3) box.append(el('div', 'more', `+${syms.length - 3} more`));
  return box;
}
const navHover = hoverTooltip(async (v, pos) => {
  const t = activeTab();
  if (!t || (t.lang !== 'c' && t.lang !== 'py') || settings.hoverInfo === false) return null;
  const { w, syms } = await findSymbols(t, v.state, pos);
  if (!w || !syms.length) return null;
  return { pos: w.from, end: w.to, above: true, create: () => ({ dom: hoverDom(syms) }) };
}, { hoverTime: 400 });
const navClick = EditorView.domEventHandlers({
  mousedown(e, v) {
    if (!(e.ctrlKey || e.metaKey) || e.button !== 0) return false;
    const pos = v.posAtCoords({ x: e.clientX, y: e.clientY });
    if (pos == null) return false;
    e.preventDefault();
    v.dispatch({ selection: { anchor: pos } });
    gotoDefinition(pos);
    return true;
  },
});

/* Jump list, as in (Lazy)Vim: Ctrl+O goes back to where a jump came from, Ctrl+I forward
 * again, across files. Jumps: go to definition, switching files, and in Vim mode every
 * motion Vim itself counts as a jump (G, gg, search, %, marks …); without Vim, a cursor
 * move of 8+ lines that didn't edit anything. */
const jl = { list: [], idx: 0, moving: false };
function curLoc(pos) {
  const t = activeTab();
  if (!t || t.kind !== 'text') return null;
  const st = view.state;
  const p = pos ?? st.selection.main.head;
  const l = st.doc.lineAt(Math.min(p, st.doc.length));
  return { path: t.path, sdk: t.sdk, line: l.number, col: p - l.from };
}
const sameLoc = (a, b) => a && b && a.path === b.path && a.line === b.line;
function pushJump(loc) {
  if (!loc || jl.moving) return;
  jl.list.length = Math.min(jl.idx, jl.list.length);     // a new jump drops the forward part
  if (!sameLoc(loc, jl.list[jl.list.length - 1])) jl.list.push(loc);
  if (jl.list.length > 100) jl.list.shift();
  jl.idx = jl.list.length;
}
async function goLoc(loc) {
  jl.moving = true;
  try {
    const i = tabs.findIndex((x) => x.path === loc.path);
    if (i >= 0) switchTab(i);
    else if (loc.sdk) await openSdkFile(loc.sdk);
    else await openFile(loc.path);
    const doc = view.state.doc;
    const l = doc.line(Math.min(Math.max(loc.line, 1), doc.lines));
    view.dispatch({ selection: { anchor: Math.min(l.from + loc.col, l.to) }, effects: EditorView.scrollIntoView(l.from, { y: 'center' }) });
    view.focus();
  } catch (e) { line(e.message, 'err'); }
  setTimeout(() => { jl.moving = false; }, 0);
}
async function jumpBack() {
  if (jl.idx >= jl.list.length) {                         // at the newest place: keep it for Ctrl+I
    const cur = curLoc();
    if (cur && !sameLoc(cur, jl.list[jl.list.length - 1])) jl.list.push(cur);
    jl.idx = jl.list.length - 1;
  }
  if (jl.idx <= 0) { setRun('no older jump'); return; }
  jl.idx--;
  await goLoc(jl.list[jl.idx]);
  setRun(`jump ${jl.idx + 1}/${jl.list.length}`);
}
async function jumpForward() {
  if (jl.idx >= jl.list.length - 1) { setRun('no newer jump'); return; }
  jl.idx++;
  await goLoc(jl.list[jl.idx]);
  setRun(`jump ${jl.idx + 1}/${jl.list.length}`);
}
async function gotoDefinition(pos) {
  const t = activeTab();
  if (!t || t.kind !== 'text') return;
  const st = view.state;
  const at = pos ?? st.selection.main.head;
  const { w, syms } = await findSymbols(t, st, at);
  if (!w) return;
  if (!syms.length) { setRun(`no definition found for ${w.name}`, 'warn'); return; }
  pushJump(curLoc(at));
  jl.moving = true;
  try { await gotoSymbol(syms[0]); } finally { setTimeout(() => { jl.moving = false; }, 0); }
}
async function gotoSymbol(s) {
  if (s.path.startsWith('/cide/') || s.path.startsWith('/usr/')) await openSdkFile(s.path, s.line);
  else await openFile(s.path, { line: s.line });
  setRun(`${s.name}: ${shortPath(s.path)}:${s.line}`);
}
async function openSdkFile(full, lineNo) {
  const path = SDK_TAB + sdkShort(full);
  let i = tabs.findIndex((x) => x.path === path);
  if (i < 0) {
    const idx = await sdkIndex();
    const text = idx && idx.files.get(full);
    if (text == null) { line(`${sdkShort(full)}: not in the toolchain`, 'err'); return; }
    const lang = /\.pyi?$/.test(full) ? 'py' : 'c';
    tabs.push({ path, sdk: full, kind: 'text', lang, size: text.length, ro: true, saved: text, dirty: false, diags: [],
      state: EditorState.create({ doc: text, extensions: extensions(lang, true) }) });
    i = tabs.length - 1;
  }
  switchTab(i);
  if (lineNo) gotoLine(lineNo);
}

// "`gpio_config' undeclared" + the header that declares it -> a hint and a quick fix
async function includeHints(path, diags) {
  const idx = await sdkIndex();
  if (!idx) return diags;
  const out = [];
  const hinted = new Map();          // line -> col of the hint
  let typeAt = 0;                    // a missing type: the parser loses its way after it
  for (const d of diags) {
    const m = /^`(\w+)' undeclared$/.exec(d.message);
    const hit = m && (idx.c.get(m[1]) || []).find((s) => s.kind !== 'field');
    if (hit && !hinted.has(d.line)) {
      out.push({ ...d, include: hit.inc, message: `'${m[1]}' is declared in ${hit.inc}: add #include ${hit.inc}` });
      hinted.set(d.line, d.col);
      if (hit.kind === 'type' && !typeAt) typeAt = d.line;
      continue;
    }
    if (hinted.has(d.line) && d.col >= hinted.get(d.line)) continue;   // errors that follow from it
    if (typeAt && d.line >= typeAt && d.severity === 'error' && !/' undeclared$/.test(d.message)) continue;
    out.push(d);
  }
  return out;
}
function insertInclude(v, inc) {
  const doc = v.state.doc;
  const text = doc.toString();
  if (new RegExp(`^\\s*#\\s*include\\s*${inc.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')}`, 'm').test(text)) return;
  let at = 0, lastInc = -1;
  for (let n = 1; n <= doc.lines; n++) if (/^\s*#\s*include\b/.test(doc.line(n).text)) lastInc = n;
  let insert = `#include ${inc}\n`;
  if (lastInc > 0) at = doc.line(lastInc).to + 1;
  else {
    const head = /^(?:\s*(?:\/\*[^]*?\*\/|\/\/[^\n]*))*\s*\n?/.exec(text)[0];   // after a leading comment
    at = head.length;
    if (at > 0) insert = `${insert}\n`;
  }
  v.dispatch({ changes: { from: Math.min(at, doc.length), insert } });
}
function addMissingIncludes() {
  const t = activeTab();
  if (!t || t.kind !== 'text' || t.ro) return;
  const incs = [...new Set((t.diags || []).filter((d) => d.include).map((d) => d.include))];
  if (!incs.length) { setRun('no missing #includes found'); return; }
  for (const inc of incs) insertInclude(view, inc);
  setRun(`added ${incs.map((i) => '#include ' + i).join(', ')}`);
}

/* ================= build / run ================= */

let problems = [];        // [{path, line, severity, message}]
function setProblems(list) {
  problems = list;
  probSel = -1;
  const errs = list.filter((d) => d.severity === 'error').length, warns = list.length - errs;
  $('sb-problems').textContent = `⊗ ${errs} ⚠ ${warns}`;
  $('pcount').hidden = !list.length;
  $('pcount').textContent = list.length;
  const box = $('p-problems');
  box.innerHTML = list.length ? '' : '<div class="dim">No problems have been detected.</div>';
  for (const d of list) {
    const r = el('div', 'prob');
    r.append(el('span', 'sev ' + d.severity, d.severity === 'error' ? '⊗' : '⚠'), el('span', null, d.message),
      el('span', 'where', `${d.path ? baseName(d.path) : ''}${d.line ? ` [Ln ${d.line}]` : ''}`));
    if (d.path) r.onclick = () => openFile(d.path, { line: d.line });
    box.append(r);
  }
  for (const t of tabs) t.diags = list.filter((d) => d.path === t.path);
  const t = activeTab();
  if (t && t.kind === 'text') showDiagnosticsFor(t);
}
function showDiagnosticsFor(t) {
  const doc = view.state.doc;
  const ds = (t.diags || []).filter((d) => d.line > 0 && d.line <= doc.lines).map((d) => {
    const l = doc.line(d.line);
    if (d.col >= 0 && d.col <= l.length) {         // the token the compiler pointed at
      const from = l.from + d.col;
      return { from, to: Math.min(l.to, from + Math.max(1, d.len || 1)), severity: d.severity, message: d.message,
        actions: d.include ? [{ name: `Add #include ${d.include}`, apply: (v) => insertInclude(v, d.include) }] : undefined };
    }
    return { from: l.from, to: Math.max(l.from, l.to), severity: d.severity, message: d.message };
  });
  view.dispatch(setDiagnostics(view.state, ds));
}
$('sb-problems').onclick = () => showPanel('problems');

let busy = false, follow = null;
function setBusy(b) { busy = b; $('build').disabled = b; $('install').disabled = b; $('run').disabled = b || !!follow; }
function setRun(text, cls = '') { const s = $('sb-run'); s.textContent = text; s.className = 'sbi ' + cls; }

// The files a build takes, by path relative to the project (C: every .c / .h under the
// folder, not nested projects; Python: the .py next to the start file). Open tabs win.
async function projectSources(p) {
  const out = {};
  const root = p.lang === 'py' ? parentOf(p.main) : p.dir;
  const want = p.lang === 'py' ? /\.py$/ : /\.(c|h)$/;
  const walk = async (d, rel, depth) => {
    await loadDir(d);
    for (const c of nodes.get(d)?.children || []) {
      const n = nodes.get(c);
      if (n.dir) {
        if (p.lang === 'py' || depth >= 6 || n.name.startsWith('.')) continue;
        await loadDir(c);
        if (isProjectDir(c)) continue;                   // a project of its own
        await walk(c, `${rel}${n.name}/`, depth + 1);
        continue;
      }
      if (!want.test(n.name)) continue;
      const open = tabs.find((t) => t.path === c);
      if (open && open.dirty) out[rel + n.name] = (open === activeTab() ? view.state : open.state).doc.toString();
      else {
        out[rel + n.name] = await fsRead(c);
        if (open) syncTab(open, out[rel + n.name]);    // changed on the SD card: reload the clean editor
      }
    }
  };
  await walk(root, '', 0);
  return out;
}

// Replace a clean tab's text with what is on the SD card now.
function syncTab(t, text) {
  if (t.dirty || t.kind !== 'text' || text === t.saved) return;
  t.saved = text;
  const st = t === activeTab() ? view.state : t.state;
  t.state = st.update({ changes: { from: 0, to: st.doc.length, insert: text } }).state;
  if (t === activeTab()) view.setState(t.state);
}

// -> {type, body} or null
// src/<app>/icon.png -> CardputerIDE/apps/<app>.icon: "CIDI", u16 w, u16 h, then w*h RGB565 (LE).
// Transparent pixels become 0xF81F (the key colour the Cardputer skips).
const ICON = 32;
async function buildIcon(app) {
  const dir = app.dir;
  const png = app.icon || (nodes.get(dir)?.children || []).find((p) => /^icon\.(png|jpe?g|gif|webp|bmp)$/i.test(baseName(p)));
  const dst = `${APPS}/${app.id}.icon`;
  if (!png) { if (nodes.get(dst)) await api(fsUrl(dst), { method: 'DELETE', raw: true }); return; }
  try {
    const bmp = await createImageBitmap(await (await api(fsUrl(png))).blob());
    const c = new OffscreenCanvas(ICON, ICON);
    const g = c.getContext('2d');
    g.imageSmoothingQuality = 'high';
    const k = Math.min(ICON / bmp.width, ICON / bmp.height);
    const w = Math.round(bmp.width * k), h = Math.round(bmp.height * k);
    g.drawImage(bmp, (ICON - w) >> 1, (ICON - h) >> 1, w, h);
    const px = g.getImageData(0, 0, ICON, ICON).data;
    const out = new DataView(new ArrayBuffer(8 + ICON * ICON * 2));
    [67, 73, 68, 73].forEach((b, i) => out.setUint8(i, b));
    out.setUint16(4, ICON, true); out.setUint16(6, ICON, true);
    for (let i = 0; i < ICON * ICON; i++) {
      const [r, gg, b, a] = px.subarray(i * 4, i * 4 + 4);
      let v = 0xF81F;
      if (a >= 128) { v = ((r >> 3) << 11) | ((gg >> 2) << 5) | (b >> 3); if (v === 0xF81F) v = 0xF81E; }
      out.setUint16(8 + i * 2, v, true);
    }
    await fsWrite(dst, new Blob([out.buffer]));
    line(`icon: ${baseName(png)} → ${dst.slice(1)}`, 'dim');
  } catch (e) { line(`icon: ${e.message}`, 'warn'); }
}
// Build = compile and check only. Run puts the build in the Cardputer's hidden Run slot
// (CardputerIDE/.run, one at a time) and runs it there; Install puts it in
// CardputerIDE/apps, which is what the Cardputer's Apps screen lists.
async function removeInstalled(id) {
  for (const ext of ['wasm', 'py', 'elf', 'icon', 'json']) await api(fsUrl(`${APPS}/${id}.${ext}`), { method: 'DELETE', raw: true });
}
async function installApp() {
  if (busy || follow) return false;
  const b = await build();
  if (!b) return false;
  const app = b.app;
  setBusy(true);
  try {
    setRun('installing…');
    await buildIcon(app);
    await api(`/apps/${app.id}?type=${b.type}`, { method: 'PUT', body: b.body });
    // the name the Apps screen shows
    await fsWrite(`${APPS}/${app.id}.json`, `${JSON.stringify({ name: app.name, project: app.dir, installed: Math.floor(Date.now() / 1000) })}\n`);
    localStorage.removeItem(changedKey(app.id));
    if (nodes.get(APPS)) await loadDir(APPS); else { await loadDir('/CardputerIDE'); await loadDir(APPS); }
    renderProject();
    line(`installed ${app.name} on the Cardputer (${APPS.slice(1)}/${app.id}.${b.type}): it is in the Apps screen now`, 'ok');
    setRun(`installed ${app.name}`, 'ok');
    return true;
  } catch (e) { line(e.message, 'err'); setRun('install failed', 'err'); return false; }
  finally { setBusy(false); }
}
async function uninstallApp(a = project) {
  if (!a) return;
  if (!isBuilt(a)) { line(`${a.name} is not installed on the Cardputer`, 'dim'); return; }
  if (!(await confirmDlg('Remove from Cardputer', `Remove "${a.name}" from the Cardputer's Apps?\n\nThe sources stay in ${a.dir.slice(1)}.`))) return;
  try {
    await removeInstalled(a.id);
    localStorage.removeItem(changedKey(a.id));
    if (nodes.get(APPS)) await loadDir(APPS);
    renderProject();
    line(`removed ${a.name} from the Cardputer`, 'dim');
  } catch (e) { line(e.message, 'err'); }
}
async function build() {
  if (busy) return null;
  if (!project) { line('No project: open a file of an app (a folder with an app.json), or make one with New App.', 'warn'); setRun('no project', 'warn'); return null; }
  const app = project;
  setBusy(true);
  showPanel('output');
  try {
    if (!(await saveAll(`${app.dir}/`))) return null;
    const dir = app.lang === 'py' ? parentOf(app.main) : app.dir;
    const srcs = await projectSources(app);
    setRun(`building ${app.name}…`);
    if (app.lang === 'py') {
      const py = Object.fromEntries(Object.entries(srcs).filter(([n]) => n.endsWith('.py')));
      const diags = [];
      if (await compilerReady) {                                 // the device's compiler, in the browser
        await sdkIndex();
        for (const [name, text] of Object.entries(py)) {
          const r = await askWorker({ type: 'checkPy', name, text });
          for (const d of r.diagnostics || []) diags.push({ ...d, path: `${dir}/${name}` });
          diags.push(...importWarnings(`${dir}/${name}`, text).map((d) => ({ ...d, live: false })));
        }
      }
      if (diags.some((d) => d.severity === 'error')) {
        setProblems(diags);
        for (const d of diags) line(`${baseName(d.path)}:${d.line}: ${d.severity}: ${d.message}`, d.severity === 'error' ? 'err' : 'warn');
        setRun('build failed', 'err');
        showPanel('problems');
        return null;
      }
      let b;
      if (!(baseName(app.main) in py)) { line(`start file ${app.main.slice(1)} not found (app.json "main")`, 'err'); setRun('build failed', 'err'); return null; }
      try { b = bundlePython(py, baseName(app.main), pyLibs); } catch (e) { setProblems([{ path: '', line: 0, severity: 'error', message: e.message }]); line(e.message, 'err'); setRun('build failed', 'err'); return null; }
      setProblems(diags);
      line(`built ${app.name}: ${b.modules.join(' + ')} (${b.text.length} bytes)`, 'ok');
      setRun(`built ${app.name}`, 'ok');
      return { app, type: 'py', body: b.text };
    }
    if (!(await compilerReady)) return null;
    const r = await askWorker({ type: 'compile', app: app.id, sources: srcs });
    if (r.fatal) { line(r.fatal, 'err'); setRun('compiler error', 'err'); return null; }
    setProblems(r.diagnostics.map((d) => ({ ...d, path: d.file ? `${dir}/${d.file}` : '' })));
    for (const d of r.diagnostics) line(`${d.file || app.name}${d.line ? ':' + d.line : ''}: ${d.severity}: ${d.message}`, d.severity === 'error' ? 'err' : 'warn');
    if (!r.ok) { setRun('build failed', 'err'); showPanel('problems'); return null; }
    line(`built ${app.name}: ${r.wasm.length} bytes in ${Math.round(r.ms)} ms`, 'ok');
    setRun(`built ${app.name}`, 'ok');
    return { app, type: 'wasm', body: r.wasm };
  } catch (e) {
    line(e.message, 'err');
    setRun('build failed', 'err');
    return null;
  } finally { setBusy(false); }
}

// MicroPython traceback -> a problem on the innermost frame
function tracebackProblems(text, p) {
  let last = null, msg = '';
  for (const l of text.split('\n')) {
    const m = /File "([^"]+)", line (\d+)/.exec(l);
    if (m) last = { file: m[1], line: +m[2] };
    if (last && /^\w*(Error|Exception|Interrupt)\b/.test(l.trim())) msg = l.trim();
  }
  if (!last) return [];
  return [{ path: join(parentOf(p.main), last.file), line: last.line, severity: 'error', message: msg || 'error' }];
}

// Build & run (default), or run the build already in CardputerIDE/apps (rebuild = false).
let lastScratch = '';      // the app whose build is in the Run slot now
async function run({ rebuild = true } = {}) {
  if (busy || follow) return;
  if (!project) { line('No project: open a file of an app (a folder with an app.json), or make one with New App.', 'warn'); setRun('no project', 'warn'); return; }
  const app = project;
  let from = '';
  if (rebuild || (lastScratch !== app.id && !isBuilt(app))) {
    const b = await build();
    if (!b) return;
    setRun('uploading…');
    try {
      // the Run slot (not installed); firmware before 0.12 ignores run=1 and installs it
      await api(`/apps/${app.id}?type=${b.type}&run=1`, { method: 'PUT', body: b.body });
    } catch (e) { line(e.message, 'err'); setRun('upload failed', 'err'); return; }
    lastScratch = app.id;
    from = '?from=run';
  } else if (lastScratch === app.id) from = '?from=run';
  setBusy(true);
  showPanel('output');
  let runLog = '';
  try {
    const info = await apiJson('/info');
    let since = info.log_end;
    const r = await api(`/run/${app.id}${from}`, { method: 'POST', raw: true });
    if (r.status === 409) { line('another app is running — press Stop first', 'err'); setRun('busy', 'err'); return; }
    if (!r.ok) throw new Error(`run: ${r.status} ${await r.text()}`);
    const { run_id } = await r.json();
    line(`─── run ${app.name} ───`, 'dim');
    setRun(`▶ running ${app.name}`, 'running');
    follow = { stopAsked: 0 };
    $('stop').disabled = false;
    $('run').disabled = true;
    while (follow) {
      const lr = await api(`/log?since=${since}`);
      const text = await lr.text();
      since = +lr.headers.get('X-Next') || since;
      if (text) { out(text); runLog += text; }
      if (+lr.headers.get('X-Done-Id') >= run_id) {
        const exit = +lr.headers.get('X-Exit');
        const st = await apiJson('/info');
        if (follow.stopAsked || st.last_err === -140) setRun(`■ ${app.name} stopped`, 'warn');
        else if (st.last_err !== 0) {
          setRun(`✗ ${app.name} failed`, 'err');
          if (app.lang === 'py') {
            const p = tracebackProblems(runLog, app);
            if (p.length) { setProblems(p); await openFile(p[0].path, { line: p[0].line }); }
          }
        } else setRun(`✓ ${app.name} exited ${exit}`, exit ? 'warn' : 'ok');
        break;
      }
      if (follow.stopAsked && Date.now() - follow.stopAsked > 4000) {
        line('the app does not stop. Restart the device (Device view → Reboot).', 'err');
        follow.stopAsked = Date.now() + 1e9;
      }
      if (!text) await new Promise((res) => setTimeout(res, 300));
    }
  } catch (e) {
    line(e.message, 'err');
    setRun('run failed', 'err');
  } finally {
    follow = null;
    $('stop').disabled = true;
    setBusy(false);
  }
}
async function restart() {
  if (follow) { await stop(); for (let i = 0; i < 50 && follow; i++) await new Promise((r) => setTimeout(r, 100)); }
  if (!follow) run();
}
async function stop() {
  if (!follow) return;
  follow.stopAsked = Date.now();
  setRun('stopping…');
  await api('/stop', { method: 'POST' }).catch((e) => line(e.message, 'err'));
}
$('build').onclick = () => build();
$('run').onclick = () => run();
$('stop').onclick = () => stop();

/* ================= device ================= */

let devLogSince = null;
let offlineCount = 0;
/* WebIDE mode ended on the Cardputer (or it is asleep): say how to get it back */
function showOffline(on) {
  let o = $('offline');
  if (!on) { if (o) o.remove(); return; }
  if (o) return;
  o = el('div'); o.id = 'offline';
  const box = el('div', 'box');
  box.append(el('h2', null, 'WebIDE is off on the Cardputer'),
    el('p', null, 'It runs only while the WebIDE screen is open on the Cardputer (Esc there stops it).'),
    el('p', null, 'On the Cardputer: WebIDE → pick Wi-Fi, Hotspot or USB cable. This page reconnects by itself (unsaved edits stay here).'),
    el('p', 'sub', 'Waiting for the Cardputer…'));
  o.append(box);
  document.body.append(o);
}
async function pollDevice() {
  try {
    const i = await apiJson('/info');
    offlineCount = 0;
    showOffline(false);
    $('sb-device').textContent = `● ${i.host || 'cardputer-ide'} ${i.ip}`;
    $('sb-device').className = 'sbi';
    lastInfo = i;
    $('titleinfo').innerHTML = '';
    $('titleinfo').append(el('span', null, `v${i.version}`));
    if (i.bat_pct >= 0) {
      const b = el('span', 'bat'); b.innerHTML = batterySvg(i.bat_pct, i.charging);
      b.append(`${i.bat_pct}%`); b.title = `${i.bat_mv} mV${i.charging ? ', charging' : ''}`;
      $('titleinfo').append(b);
    }
    if (!$('statuspop').hidden) renderStatus();
    renderDevice(i);
    if (devLogSince === null) devLogSince = Math.max(0, i.log_end - 4000);
    if (!follow) {
      const lr = await api(`/log?since=${devLogSince}`);
      const text = await lr.text();
      devLogSince = +lr.headers.get('X-Next') || devLogSince;
      if (text) out(text, null, 'p-devlog');
    }
  } catch {
    $('sb-device').textContent = '● offline';
    $('sb-device').className = 'sbi offline';
    if (++offlineCount >= 2) showOffline(true);
  }
}
/* ---- status popover (title bar, right) ---- */
let lastInfo = null;
function batterySvg(pct, charging) {
  const w = Math.max(0, Math.min(14, Math.round(pct * 14 / 100)));
  const c = charging ? 'var(--running)' : pct <= 15 ? 'var(--err)' : pct <= 35 ? 'var(--warn)' : 'var(--ok)';
  return `<svg class="batt" viewBox="0 0 20 11"><rect x=".5" y=".5" width="17" height="10" rx="2" fill="none" stroke="currentColor" opacity=".7"/>` +
    `<rect x="18" y="3.5" width="1.6" height="4" rx=".6" fill="currentColor" opacity=".7"/><rect x="2" y="2" width="${w}" height="7" rx="1" fill="${c}"/>` +
    (charging ? '<path d="M9.8 1.6 7 5.8h2.4L8.2 9.4l3-4.4H8.8z" fill="var(--fg-strong)"/>' : '') + '</svg>';
}
const fmtKB = (b) => b >= 1048576 ? `${(b / 1048576).toFixed(1)} MB` : `${Math.round(b / 1024)} KB`;
const fmtUp = (s) => s >= 86400 ? `${Math.floor(s / 86400)}d ${Math.floor(s % 86400 / 3600)}h` : s >= 3600 ? `${Math.floor(s / 3600)}h ${Math.floor(s % 3600 / 60)}m` : `${Math.floor(s / 60)}m ${s % 60}s`;
function gauge(frac, cls) { const g = el('div', 'gauge ' + (cls || '')); const i = el('i'); i.style.width = `${Math.max(0, Math.min(100, frac * 100)).toFixed(1)}%`; g.append(i); return g; }
function sigBars(rssi) {
  const n = rssi >= -55 ? 4 : rssi >= -65 ? 3 : rssi >= -75 ? 2 : 1;
  const b = el('span', 'bars');
  for (let k = 0; k < 4; k++) { const i = el('i', k < n ? 'on' : null); i.style.height = `${S(4 + k * 2.6)}px`; b.append(i); }
  return b;
}
function renderStatus() {
  const p = $('statuspop'), i = lastInfo;
  p.innerHTML = '';
  if (!i) { p.append(el('div', 'sub', 'Cardputer not reachable')); return; }
  const h = el('h4'); h.append(`CardputerIDE ${i.version}`, el('span', 'dim', i.slot ? `(${i.slot})` : ''));
  p.append(h);
  const row = (k, ...v) => { const r = el('div', 'srow'); const vv = el('div'); vv.append(...v); r.append(el('span', 'k', k), vv); p.append(r); };
  if (i.bat_pct >= 0) {
    const t = el('div', 'batrow'); t.innerHTML = batterySvg(i.bat_pct, i.charging);
    t.append(` ${i.bat_pct}%`, el('span', 'sub', `  ${(i.bat_mv / 1000).toFixed(2)} V · ${i.usb ? 'on USB (charges only with the power switch on)' : i.charging ? 'charging (voltage rising)' : 'on battery'}`));
    row('Battery', t, gauge(i.bat_pct / 100, i.bat_pct <= 15 ? 'bad' : i.bat_pct <= 35 ? 'warn' : 'ok'));
  } else row('Battery', el('span', 'sub', 'no battery (USB power)'));
  if (i.heap_total) {
    const used = i.heap_total - i.heap;
    row('Memory', `${fmtKB(used)} used of ${fmtKB(i.heap_total)}`, gauge(used / i.heap_total, used / i.heap_total > .85 ? 'bad' : used / i.heap_total > .7 ? 'warn' : ''),
      el('div', 'sub', `free ${fmtKB(i.heap)} · largest block ${fmtKB(i.heap_max)} · lowest ${fmtKB(i.heap_min)}`));
  } else row('Memory', `${fmtKB(i.heap)} free`, el('div', 'sub', `largest block ${fmtKB(i.heap_max)}`));
  if (i.sd_total_mb) {
    const used = i.sd_total_mb - i.sd_free_mb;
    row('SD card', `${(used / 1024).toFixed(1)} GB used of ${(i.sd_total_mb / 1024).toFixed(1)} GB`, gauge(used / i.sd_total_mb, used / i.sd_total_mb > .9 ? 'bad' : ''));
  }
  const via = location.hostname === '192.168.7.1' || (i.usb && !i.ip) ? 'USB cable' : i.net_mode === 'hotspot' ? 'hotspot' : 'Wi-Fi';
  row('Connected', via + (i.usb && via !== 'USB cable' ? ' (USB also plugged in)' : ''), el('div', 'sub', `${i.ip || '192.168.7.1'} · ${i.host}.local`));
  if (via !== 'USB cable' && i.net_mode === 'wifi' && i.rssi) {
    const s = el('div'); s.append(sigBars(i.rssi), `${i.ssid || ''}`, el('span', 'sub', `  ${i.rssi} dBm`));
    row('Wi-Fi', s);
  } else if (i.net_mode === 'hotspot') row('Hotspot', `${i.ap_clients} device(s) on it`);
  else if (i.net_mode === 'off') row('Wi-Fi', el('span', 'sub', 'off'));
  row('App', i.state === 'running' ? `running ${i.app}` : 'idle', i.state !== 'running' && i.run_id ? el('div', 'sub', `last exit ${i.last_exit}${i.last_err ? ` (err ${i.last_err})` : ''}`) : '');
  if (i.uptime !== undefined) row('Uptime', fmtUp(i.uptime));
}
function toggleStatus(show = $('statuspop').hidden) {
  $('statuspop').hidden = !show;
  $('statusbtn').classList.toggle('open', show);
  if (show) { renderStatus(); pollDevice(); }
}
$('statusbtn').onclick = (e) => { e.stopPropagation(); toggleStatus(); };
document.addEventListener('pointerdown', (e) => {
  if (!$('statuspop').hidden && !e.target.closest('#statuspop') && !e.target.closest('#statusbtn')) toggleStatus(false);
});

function renderDevice(i) {
  if ($('view-device').hidden) return;
  const d = $('devinfo');
  d.innerHTML = '';
  const rows = [['Version', i.version], ['Address', `${i.ip}  (${i.host}.local)`], ['Heap', `${Math.round(i.heap / 1024)} KB free, largest ${Math.round(i.heap_max / 1024)} KB`],
    ['Runner', i.state + (i.app ? ` · ${i.app}` : '')], ['Last exit', `${i.last_exit} (err ${i.last_err})`]];
  for (const [k, v] of rows) { const r = el('div'); r.append(el('span', 'k', k), el('span', null, v)); d.append(r); }
  const b1 = el('button', null, 'Wi-Fi settings'); b1.onclick = () => window.open('/wifi', '_blank');
  const b2 = el('button', null, 'Device log'); b2.onclick = () => showPanel('devlog');
  const b3 = el('button', 'danger', 'Reboot'); b3.onclick = reboot;
  d.append(b1, b2, b3);
}
async function reboot() {
  if (!(await confirmDlg('Reboot', 'Restart the Cardputer?', 'Reboot'))) return;
  await api('/reboot', { method: 'POST', raw: true }).catch(() => {});
  line('device restarting…', 'dim');
}
// Updates from the internet (the Cardputer downloads them itself): /update
async function checkUpdates() {
  showPanel('output');
  const wait = async () => {
    for (let i = 0; i < 900; i++) {
      const u = await apiJson('/update');
      if (u.state === 'downloading' && u.total) setRun(`updating: ${u.what} ${Math.round(u.done / u.total * 100)}%`, 'running');
      if (u.state !== 'checking' && u.state !== 'downloading') return u;
      await new Promise((r) => setTimeout(r, 700));
    }
    return apiJson('/update');
  };
  try {
    setRun('checking for updates…', 'running');
    let u = await apiJson('/update?check=1');
    if (!u.accepted) { line('the Cardputer is busy with another update', 'warn'); return; }
    u = await wait();
    if (!u.checked) { line(`update check failed: ${u.msg}`, 'err'); setRun('update check failed', 'err'); return; }
    line(`firmware ${u.current} → latest ${u.latest} · web IDE on SD: ${u.www || 'none'}`, 'dim');
    if (!u.fw_newer && !u.www_stale) { line('everything is up to date', 'ok'); setRun('up to date', 'ok'); return; }
    const what = u.fw_newer ? 'all' : 'www';
    if (!(await modal({ title: 'Update', body: `Install ${u.latest}${u.fw_newer ? ' (firmware + web IDE)' : ' (web IDE)'}?` +
      (u.fw_newer ? '\n\nThe Cardputer restarts when it is done. If the new firmware fails to start, it goes back to the current one.' : ''), ok: 'Update' }))) { setRun(''); return; }
    await apiJson(`/update?what=${what}`, { method: 'POST' });
    u = await wait().catch(() => ({ state: 'done', msg: 'restarting' }));
    line(u.state === 'error' ? `update failed: ${u.msg}` : `update: ${u.msg}`, u.state === 'error' ? 'err' : 'ok');
    if (what === 'all' && u.state !== 'error') {
      for (let i = 0; i < 40; i++) {
        await new Promise((r) => setTimeout(r, 1500));
        try { const info = await apiJson('/info'); line(`back: v${info.version} — reload the page for the new IDE`, 'ok'); setRun(`firmware v${info.version}`, 'ok'); return; } catch { /* booting */ }
      }
    } else if (u.state !== 'error') { line('reload the page to use the new IDE', 'ok'); setRun('IDE updated — reload', 'ok'); }
  } catch (e) { line(e.message, 'err'); setRun('update failed', 'err'); }
}
// Firmware update over the air: POST /ota with a cardputer_ide.bin
function updateFirmware() {
  const inp = el('input');
  inp.type = 'file'; inp.accept = '.bin';
  inp.onchange = async () => {
    const f = inp.files[0];
    if (!f) return;
    if (!(await confirmDlg('Update firmware', `Install ${f.name} (${fmtSize(f.size)}) on the Cardputer and restart it?\n\nIf the new firmware fails to start, the Cardputer goes back to the current one.`, 'Update'))) return;
    showPanel('output');
    line(`uploading ${f.name}…`, 'dim');
    setRun('updating firmware…', 'running');
    try {
      const r = await apiJson('/ota', { method: 'POST', body: f });
      line(`firmware ${r.version} written to ${r.slot} in ${(r.ms / 1000).toFixed(1)} s — restarting`, 'ok');
      setRun('restarting…');
      for (let i = 0; i < 40; i++) {
        await new Promise((res) => setTimeout(res, 1500));
        try { const info = await apiJson('/info'); line(`back: v${info.version}`, 'ok'); setRun(`firmware v${info.version}`, 'ok'); return; } catch { /* still booting */ }
      }
      line('the Cardputer did not come back yet — check its screen', 'warn');
    } catch (e) { line(e.message, 'err'); setRun('update failed', 'err'); }
  };
  inp.click();
}
async function signOut() { await fetch('/auth/logout', { method: 'POST' }); location.reload(); }

/* ================= activity bar / layout ================= */

function showView(v) {
  for (const b of document.querySelectorAll('#activity button[data-view]')) b.classList.toggle('active', b.dataset.view === v);
  for (const s of ['explorer', 'device']) $('view-' + s).hidden = s !== v;
  $('sidebar').hidden = false; $('sash').hidden = false;
  if (v === 'device') pollDevice();
}
for (const b of document.querySelectorAll('#activity button[data-view]')) {
  b.onclick = () => {
    if (b.classList.contains('active') && !$('sidebar').hidden) { $('sidebar').hidden = true; $('sash').hidden = true; }
    else showView(b.dataset.view);
  };
}
$('settingsbtn').onclick = () => openSettings();
function drag(sash, onMove) {
  sash.onpointerdown = (e) => {                   // mouse, pen and touch
    e.preventDefault();
    sash.setPointerCapture(e.pointerId);
    const mv = (ev) => onMove(ev);
    const up = () => { sash.removeEventListener('pointermove', mv); sash.removeEventListener('pointerup', up); sash.removeEventListener('pointercancel', up); };
    sash.addEventListener('pointermove', mv); sash.addEventListener('pointerup', up); sash.addEventListener('pointercancel', up);
  };
}
drag($('sash'), (e) => { $('sidebar').style.width = Math.max(S(160), Math.min(S(600), e.clientX - $('activity').offsetWidth)) + 'px'; });
drag($('psash'), (e) => { $('panel').style.height = Math.max(S(80), Math.min(innerHeight - S(200), innerHeight - e.clientY - $('statusbar').offsetHeight)) + 'px'; });

/* ================= settings dialog ================= */
// Everything in one place: IDE settings, shortcuts, files, and the Cardputer itself (/device, /wifi/*).

let recording = null;      // {id, parts: [], replace}
let kbFilter = '';
let sdTab = 'editor';
let dev = null;            // last GET /device
const ICO = (d) => `<svg viewBox="0 0 24 24"><path d="${d}" fill="none" stroke="currentColor" stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round"/></svg>`;
const SD_TABS = [
  ['editor', 'Editor', ICO('M4 5h16v14H4zM8 9l-2 3 2 3M16 9l2 3-2 3M13 8l-2 8')],
  ['keys', 'Keyboard Shortcuts', ICO('M3 7h18v10H3zM6 10h1M9 10h1M12 10h1M15 10h1M18 10h0M7 14h10')],
  ['files', 'Files', ICO('M14 3H7a2 2 0 0 0-2 2v14a2 2 0 0 0 2 2h10a2 2 0 0 0 2-2V8zM14 3v5h5M9 14l2 2 4-4')],
  ['display', 'Display, Sound & Power', ICO('M12 3v2M12 19v2M5 12H3M21 12h-2M6.3 6.3 5 5M19 19l-1.3-1.3M6.3 17.7 5 19M19 5l-1.3 1.3M12 8a4 4 0 1 0 0 8 4 4 0 0 0 0-8z')],
  ['network', 'Network', ICO('M2 9a15 15 0 0 1 20 0M5 12.5a10 10 0 0 1 14 0M8.5 16a5 5 0 0 1 7 0M12 19.5h0')],
  ['security', 'Password', ICO('M6 11h12v9H6zM8.5 11V8a3.5 3.5 0 0 1 7 0v3')],
  ['system', 'Device & Updates', ICO('M7 3h10v18H7zM10 6h4M11 18h2')],
];
const TIMES = [[0, 'Never'], [30, '30 seconds'], [60, '1 minute'], [120, '2 minutes'], [300, '5 minutes'], [600, '10 minutes'], [1800, '30 minutes'], [3600, '1 hour']];

function openSettings(tab) {
  if (tab) sdTab = tab;
  $('settings-dlg').hidden = false;
  renderSettingsDlg();
  if (['display', 'network', 'security', 'system'].includes(sdTab)) loadDevice();
}
function closeSettings() {
  $('settings-dlg').hidden = true;
  recording = null;
  focusEditor();
}
$('sd-close').onclick = closeSettings;
$('settings-dlg').addEventListener('pointerdown', (e) => { if (e.target === $('settings-dlg')) closeSettings(); });

async function loadDevice() {
  try { dev = await apiJson('/device'); } catch (e) { dev = { error: e.message }; }
  if (!$('settings-dlg').hidden) renderSettingsDlg();
}
async function putDevice(patch) {
  try {
    dev = await apiJson('/device', { method: 'PUT', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(patch) });
    return true;
  } catch (e) { line(`device settings: ${e.message}`, 'err'); return false; }
}

function renderSettingsDlg() {
  const nav = $('sd-nav');
  nav.innerHTML = '';
  nav.append(el('div', 't', 'SETTINGS'));
  for (const [id, label, icon] of SD_TABS) {
    const b = el('button', id === sdTab ? 'on' : '');
    b.innerHTML = icon;
    b.append(el('span', null, label));
    b.onclick = () => { sdTab = id; recording = null; renderSettingsDlg(); if (['display', 'network', 'security', 'system'].includes(id)) loadDevice(); };
    nav.append(b);
  }
  $('sd-title').textContent = SD_TABS.find((t) => t[0] === sdTab)[1];
  const body = $('sd-body');
  const keep = body.querySelector('#kb-filter') === document.activeElement;
  const scroll = body.scrollTop;
  body.innerHTML = '';
  ({ editor: tabEditor, keys: tabKeys, files: tabFiles, display: tabDisplay, network: tabNetwork,
    security: tabSecurity, system: tabSystem })[sdTab](body);
  body.scrollTop = scroll;
  if (keep) { const ff = $('kb-filter'); ff.focus(); ff.setSelectionRange(ff.value.length, ff.value.length); }
}

/* ---- small builders ---- */
function field(label, desc, ...inputs) {
  const r = el('div', 'set-row');
  const l = el('div', 'set-l');
  l.append(el('div', 'set-name', label), el('div', 'set-desc', desc));
  r.append(l, ...inputs);
  return r;
}
function btn(text, fn, cls = '') { const b = el('button', 'b ' + cls, text); b.onclick = fn; return b; }
function select(options, value, onchange) {
  const s = el('select');
  for (const [v, t] of options) { const o = el('option', null, t); o.value = String(v); s.append(o); }
  s.value = String(value);
  if (s.value !== String(value)) { const o = el('option', null, String(value)); o.value = String(value); s.append(o); s.value = String(value); }
  s.onchange = () => onchange(s.value);
  return s;
}
function check(value, onchange) { const c = el('input'); c.type = 'checkbox'; c.checked = !!value; c.onchange = () => onchange(c.checked); return c; }
function needDevice(body) {
  if (dev && !dev.error) return true;
  body.append(el('p', 'note', dev && dev.error ? `Cannot reach the Cardputer: ${dev.error}` : 'Loading from the Cardputer…'));
  if (dev && dev.error) body.append(el('div', 'btns'), btn('Retry', loadDevice));
  return false;
}
const setIde = (k, v) => { settings[k] = v; applySettings(); saveSettings(); };

/* ---- Editor ---- */
function tabEditor(body) {
  body.append(el('p', 'note', `Saved on the SD card: ${SETTINGS_PATH.slice(1)}`));
  body.append(
    field('Theme', 'Dark, light, or follow the computer. Also the button above the gear.',
      select([['dark', 'Dark'], ['light', 'Light'], ['system', 'System']], settings.theme || 'dark', (v) => setIde('theme', v))),
    field('Live check', 'Mark C and Python errors while you type. Runs in the browser (Python with the Cardputer\'s own MicroPython compiler); the Cardputer does no work.',
      check(settings.liveCheck !== false, (v) => setLiveCheck(v))),
    field('Hover info', 'Show a function\'s declaration and description when the mouse rests on it. F12 or Ctrl/Cmd+click goes to the definition either way.',
      check(settings.hoverInfo !== false, (v) => setIde('hoverInfo', v))),
    field('Auto save', 'Save a file 1 s after you stop typing, and when the IDE goes to the background. settings.json still saves by hand.',
      check(settings.autoSave, (v) => { setIde('autoSave', v); if (v) autoSaveAll(); })),
    field('Vim mode', 'Vim keys in the editor. Ctrl+h/j/k/l move between explorer, editor and panel; Shift+H/L switch tabs; Shift+T closes.',
      check(settings.vim, (v) => setIde('vim', v))),
    field('UI scale', 'Size of the whole IDE, text included (⌘= / ⌘- / ⌘0). Kept in this browser only, so a tablet and a computer can each have their own.',
      select(UI_SCALES.map((v) => [v, `${Math.round(v * 100)}%`]), uiScale, (v) => setUiScale(+v))),
    field('Font size', 'Editor font size in px at 100% UI scale.', (() => {
      const n = el('input'); n.type = 'number'; n.min = 9; n.max = 28; n.step = 0.5; n.value = settings.fontSize;
      n.onchange = () => { const x = +n.value; if (x >= 9 && x <= 28) setIde('fontSize', x); };
      return n;
    })()),
    field('Tab size', 'Spaces per indent level (also used by Format Document).', (() => {
      const n = el('input'); n.type = 'number'; n.min = 1; n.max = 8; n.value = settings.tabSize;
      n.onchange = () => { const x = +n.value; if (x >= 1 && x <= 8) setIde('tabSize', x); };
      return n;
    })()),
    field('Word wrap', 'Wrap long lines in the editor.', check(settings.wordWrap, (v) => setIde('wordWrap', v))),
  );
  const b = el('div', 'btns');
  b.append(btn('Open settings.json', () => { closeSettings(); openFile(SETTINGS_PATH); }));
  body.append(b);
}

/* ---- Keyboard shortcuts ---- */
function setKeys(id, list) {
  const c = keys.byId.get(id);
  const def = (c.keys || []).map(normalize).join('|');
  const kb = { ...(settings.keybindings || {}) };
  if (list === null || list.map(normalize).join('|') === def) delete kb[id]; else kb[id] = list;
  settings.keybindings = kb;
  keys.setOverrides(kb);
  saveSettings();
  renderSettingsDlg();
}
function tabKeys(body) {
  body.append(el('p', 'note', 'Click ✎ and press the keys (two presses = chord), Enter to save, Esc to cancel. ＋ adds another key, ↺ resets.'));
  const f = el('input', 'kb-filter');
  f.id = 'kb-filter'; f.placeholder = 'Search commands or keys'; f.value = kbFilter;
  f.oninput = () => { kbFilter = f.value; renderSettingsDlg(); };
  body.append(f);
  const table = el('table', 'kb');
  const hr = el('tr');
  for (const h of ['Command', 'Keybinding', 'When', '']) hr.append(el('th', null, h));
  table.append(hr);
  const q = kbFilter.trim().toLowerCase();
  for (const c of COMMANDS) {
    const list = keys.keysFor(c.id);
    const shown = list.map(formatKey).join('  ');
    if (q && !(c.label + ' ' + c.id + ' ' + shown + ' ' + list.join(' ')).toLowerCase().includes(q)) continue;
    const tr = el('tr', keys.isCustom(c.id) ? 'custom' : '');
    const name = el('td');
    name.append(el('div', null, c.label), el('div', 'kid', c.id));
    const kt = el('td', 'keys');
    if (recording && recording.id === c.id) {
      const box = el('input', 'kb-rec');
      box.readOnly = true;
      box.value = recording.parts.length ? recording.parts.map(formatKey).join(' ') : 'press keys…';
      kt.append(box);
      setTimeout(() => box.focus(), 0);
      box.onkeydown = (e) => {
        e.preventDefault(); e.stopPropagation();
        const k = eventKey(e);
        if (!k) return;
        if (k === 'escape') { recording = null; renderSettingsDlg(); return; }
        if (k === 'enter' && recording.parts.length) {
          const b = portable(recording.parts.join(' '));
          const clash = keys.conflicts(c.id, b);
          const next = recording.replace ? [b] : [...list.filter((x) => normalize(x) !== normalize(b)), b];
          recording = null;
          setKeys(c.id, next);
          if (clash.length) line(`${formatKey(b)} is also used by: ${clash.map((x) => x.label).join(', ')}`, 'warn');
          return;
        }
        recording.parts = recording.parts.length >= 2 ? [k] : [...recording.parts, k];
        box.value = recording.parts.map(formatKey).join(' ');
      };
      box.onblur = () => setTimeout(() => { if (recording && recording.id === c.id) { recording = null; renderSettingsDlg(); } }, 150);
    } else {
      for (const k of list) {
        const chip = el('kbd', null, formatKey(k));
        const conf = keys.conflicts(c.id, k);
        if (conf.length) { chip.className = 'clash'; chip.title = 'Also used by: ' + conf.map((x) => x.label).join(', '); }
        kt.append(chip, ' ');
      }
      if (!list.length) kt.append(el('span', 'dim', '—'));
    }
    const acts = el('td', 'acts');
    const ib = (txt, title, fn) => { const b = el('button', 'ib', txt); b.title = title; b.onclick = fn; acts.append(b); };
    ib('✎', 'Change keybinding', () => { recording = { id: c.id, parts: [], replace: true }; renderSettingsDlg(); });
    ib('＋', 'Add another keybinding', () => { recording = { id: c.id, parts: [], replace: false }; renderSettingsDlg(); });
    if (list.length) ib('✕', 'Remove keybinding', () => setKeys(c.id, []));
    if (keys.isCustom(c.id)) ib('↺', 'Reset to default', () => setKeys(c.id, null));
    tr.append(name, kt, el('td', 'when', WHEN_LABEL[c.when] || c.when), acts);
    table.append(tr);
  }
  body.append(table);
  const b = el('div', 'btns');
  b.append(btn('Reset all shortcuts', async () => {
    if (await confirmDlg('Reset shortcuts', 'Reset every keyboard shortcut to the default?', 'Reset')) {
      settings.keybindings = {}; keys.setOverrides({}); saveSettings(); renderSettingsDlg();
    }
  }));
  body.append(b);
}

/* ---- Files ---- */
function tabFiles(body) {
  body.append(el('h3', null, 'Read-only files'),
    el('p', 'note', 'One SD card path per line (files or folders). They show dimmed at the bottom of their folder; editing, renaming, moving or deleting them asks once more.'));
  const ta = el('textarea');
  ta.value = roList().map((p) => p.slice(1)).join('\n');
  const msg = el('div', 'msg');
  const b = el('div', 'btns');
  b.append(btn('Save', () => {
    settings.readOnly = ta.value.split('\n').map((x) => x.trim().replace(/^\/+|\/+$/g, '')).filter(Boolean);
    applySettings(); saveSettings(); renderTree();
    msg.textContent = 'saved'; msg.className = 'msg ok';
  }, 'primary'), btn('Restore default', () => { ta.value = DEFAULT_SETTINGS.readOnly.join('\n'); }));
  body.append(ta, b, msg);
  body.append(el('h3', null, 'Folders on the SD card'));
  const kv = el('div', 'kv');
  for (const [k, v] of [['Apps', 'any folder with an app.json (new ones go to ' + SRC.slice(1) + ')'], ['Built apps', `${APPS.slice(1)}/`], ['Web IDE', 'CardputerIDE/www/'], ['IDE settings', SETTINGS_PATH.slice(1)]]) {
    kv.append(el('span', 'k', k), el('span', null, v));
  }
  body.append(kv);
}

/* ---- Display & power (Cardputer) ---- */
let previewTimer = 0;
function slider(min, max, value, onPreview, onSave) {
  const wrap = el('span');
  wrap.style.display = 'inline-flex'; wrap.style.alignItems = 'center'; wrap.style.gap = `${S(10)}px`;
  const r = el('input'); r.type = 'range'; r.min = min; r.max = max; r.value = value;
  const v = el('span', 'val', `${value}%`);
  r.oninput = () => {
    v.textContent = `${r.value}%`;
    clearTimeout(previewTimer);
    previewTimer = setTimeout(() => onPreview(+r.value), 60);
  };
  r.onchange = () => onSave(+r.value);
  wrap.append(r, v);
  return wrap;
}
const preview = (pct) => api('/device/preview', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ brightness: pct }) }).catch(() => {});
function tabDisplay(body) {
  if (!needDevice(body)) return;
  body.append(el('p', 'note', 'Activity = a key on the Cardputer or something done in the IDE (save, build, run, upload, settings). The same on battery and on USB. While WebIDE runs on the Cardputer it does not go to deep sleep (the screen still dims and turns off); WebIDE keeps running until Esc on the Cardputer. It charges only with its power switch on.'));
  body.append(el('h3', null, 'Brightness'),
    field('Screen brightness', 'Normal backlight level. Also Opt+[ / Opt+] on the Cardputer, anywhere.',
      slider(5, 100, dev.brightness, preview, (x) => putDevice({ brightness: x }))),
    field('Dimmed brightness', 'Backlight level after "Dim after".',
      slider(0, 100, dev.dim_brightness, preview, async (x) => { await putDevice({ dim_brightness: x }); })),
    el('h3', null, 'Sound'),
    field('Volume', 'One volume for every sound: apps, Music, Synth, Messenger, Clock. Also Fn+[ / Fn+] on the Cardputer, anywhere. The Clock timer still rings when muted.',
      select([[0, 'Mute'], ...[10, 20, 30, 40, 50, 60, 70, 80, 90, 100].map((v) => [v, `${v}%`])], dev.volume ?? 60, (v) => putDevice({ volume: +v }))),
    el('h3', null, 'When idle'),
    field('Dim after', 'No key pressed for this long: dim the screen.',
      select(TIMES, dev.dim_after, (v) => putDevice({ dim_after: +v }))),
    field('Screen off after', 'Backlight off. The next key turns it on (that key does nothing else).',
      select(TIMES, dev.off_after, (v) => putDevice({ off_after: +v }))),
    field('Sleep after', 'Deep sleep: Wi-Fi off, almost no power. Only the G0 button wakes it (it starts again).',
      select(TIMES, dev.sleep_after, (v) => putDevice({ sleep_after: +v }))),
  );
  const b = el('div', 'btns');
  b.append(btn('Sleep now', async () => {
    if (!(await confirmDlg('Sleep now', 'Put the Cardputer into deep sleep now? The IDE loses the connection until you press a key on it.', 'Sleep'))) return;
    await api('/device/sleep', { method: 'POST' }).catch(() => {});
    line('Cardputer is going to sleep — press any key on it to wake it', 'dim');
  }));
  body.append(b);
}

/* ---- Wi-Fi & network ---- */
let wifi = null, scanResult = null, scanning = false, wifiMsg = '';
async function loadWifi() {
  try { wifi = await apiJson('/wifi/status'); } catch (e) { wifi = { error: e.message }; }
  if (!$('settings-dlg').hidden && sdTab === 'network') renderSettingsDlg();
}
const form = (o) => Object.entries(o).map(([k, v]) => `${encodeURIComponent(k)}=${encodeURIComponent(v)}`).join('&');
const postForm = (url, o) => api(url, { method: 'POST', headers: { 'Content-Type': 'application/x-www-form-urlencoded' }, body: form(o) });
function bars(rssi) {
  const n = rssi >= -55 ? 4 : rssi >= -65 ? 3 : rssi >= -75 ? 2 : rssi ? 1 : 0;
  const b = el('span', 'bars');
  for (let i = 0; i < 4; i++) { const x = el('i', i < n ? 'on' : ''); x.style.height = `${S(4 + i * 3)}px`; b.append(x); }
  return b;
}
async function joinWifi(ssid, open, saved) {
  let pass = '';
  if (!open && !saved) {
    pass = await ask(`Join ${ssid}`, 'Password', '');
    if (pass === null) return;
  }
  if (!(await modal({ title: 'Join network', body: `Join "${ssid}"?\n\nIf this computer reaches the Cardputer over the current Wi-Fi, the IDE may lose the connection until both are on the same network.`, ok: 'Join' }))) return;
  wifiMsg = `joining ${ssid}…`;
  renderSettingsDlg();
  try {
    const r = await apiJson('/wifi/join', { method: 'POST', headers: { 'Content-Type': 'application/x-www-form-urlencoded' }, body: form(saved && !pass ? { ssid } : { ssid, pass }) });
    for (let i = 0; i < 40; i++) {
      await new Promise((res) => setTimeout(res, 1000));
      const st = await apiJson('/wifi/status').catch(() => null);
      if (st && st.join_done_id >= r.id) { wifi = st; wifiMsg = st.join_ok ? `connected to ${ssid}` : `could not join ${ssid}: ${st.reason}`; break; }
    }
  } catch (e) { wifiMsg = `join failed: ${e.message}`; }
  renderSettingsDlg();
}
function tabNetwork(body) {
  if (!needDevice(body)) return;
  if (!wifi) { loadWifi(); body.append(el('p', 'note', 'Loading…')); return; }
  if (wifi.error) { body.append(el('p', 'note', wifi.error)); return; }
  const mode = dev.net_mode || wifi.mode || 'wifi';
  body.append(el('h3', null, 'Mode'),
    field('Radio', mode === 'hotspot'
      ? 'The hotspot is on for this WebIDE session. It goes off when WebIDE stops on the Cardputer, and the radio goes back to the saved mode.'
      : 'Wi-Fi joins a network, Off saves battery. The hotspot is started from the Cardputer: WebIDE → Hotspot.',
      select(mode === 'hotspot' ? [['hotspot', 'Hotspot (this session)'], ['wifi', 'Wi-Fi'], ['off', 'Off']] : [['wifi', 'Wi-Fi'], ['off', 'Off']], mode, async (v) => {
        if (v !== mode && mode !== 'off' && !(await confirmDlg('Network mode',
          'A browser connected through Wi-Fi or the hotspot loses the Cardputer when this changes. The USB cable keeps working.', 'Change'))) {
          renderSettingsDlg(); return;
        }
        await putDevice({ net_mode: v });
        setTimeout(loadWifi, 1500);
      })));
  if (mode === 'off') {
    body.append(el('p', 'note', 'Wi-Fi is off. Choose Wi-Fi above, or on the Cardputer: Network → Mode.'));
  } else if (mode === 'hotspot') {
    const kv = el('div', 'kv');
    kv.append(el('span', 'k', 'Name'), el('span', null, wifi.ap_ssid || dev.hotspot_ssid || '—'),
      el('span', 'k', 'Devices'), el('span', null, String(wifi.ap_clients ?? 0)),
      el('span', 'k', 'Turns off'), el('span', null, wifi.ap_off_in >= 0 ? `in ${Math.ceil(wifi.ap_off_in / 60)} min if unused` : 'not while someone is on it'));
    body.append(el('h3', null, 'Hotspot'), kv, el('p', 'note', 'Its password is on the Cardputer\'s WebIDE screen.'));
  }
  if (mode !== 'wifi') return;
  body.append(el('h3', null, 'Wi-Fi'));
  const kv = el('div', 'kv');
  const st = el('span');
  st.append(`${wifi.state}${wifi.ssid ? ' · ' + wifi.ssid : ''} `, wifi.state === 'connected' ? bars(wifi.rssi) : '');
  kv.append(el('span', 'k', 'Status'), st, el('span', 'k', 'Address'), el('span', null, wifi.ip ? `${wifi.ip}  ·  ${wifi.host}.local` : '—'));
  body.append(kv);
  if (wifiMsg) body.append(el('div', 'msg' + (/could not|failed/.test(wifiMsg) ? ' err' : ' ok'), wifiMsg));
  body.append(el('h3', null, 'Saved networks'));
  const saved = el('div', 'list');
  if (!wifi.saved.length) saved.append(el('div', 'li dim', 'none yet'));
  for (const s of wifi.saved) {
    const li = el('div', 'li');
    li.append(el('span', 'grow', s));
    if (s === wifi.ssid && wifi.state === 'connected') li.append(el('span', 'pill ok', 'connected'));
    else li.append(btn('Connect', () => joinWifi(s, false, true)));
    li.append(btn('Forget', async () => {
      if (!(await confirmDlg('Forget network', `Forget "${s}"? The Cardputer stops joining it.`, 'Forget'))) return;
      await postForm('/wifi/forget', { ssid: s }).catch((e) => line(e.message, 'err'));
      loadWifi();
    }));
    saved.append(li);
  }
  body.append(saved);
  const h = el('h3', null, 'Networks nearby ');
  body.append(h);
  const sb = el('div', 'btns');
  sb.append(btn(scanning ? 'Scanning…' : 'Scan', async () => {
    if (scanning) return;
    scanning = true; renderSettingsDlg();
    try { scanResult = await apiJson('/wifi/scan'); } catch (e) { scanResult = []; wifiMsg = `scan failed: ${e.message}`; }
    scanning = false; renderSettingsDlg();
  }));
  body.append(sb);
  if (scanResult) {
    const list = el('div', 'list');
    if (!scanResult.length) list.append(el('div', 'li dim', 'no networks found'));
    for (const n of scanResult) {
      const li = el('div', 'li');
      li.append(bars(n.rssi), el('span', 'grow', n.ssid), el('span', 'pill', n.open ? 'open' : '🔒'));
      if (n.saved) li.append(el('span', 'pill', 'saved'));
      li.append(btn('Join', () => joinWifi(n.ssid, n.open, n.saved)));
      list.append(li);
    }
    body.append(list);
  }
}

/* ---- Password ---- */
function tabSecurity(body) {
  if (!needDevice(body)) return;
  body.append(el('p', 'note', dev.password_set
    ? 'The IDE asks for a password. It can also be changed on the Cardputer (WebIDE menu).'
    : 'No password: anyone on the same network can open the IDE.'));
  const a = el('input'); a.type = 'password'; a.placeholder = 'New password (4-64 characters)'; a.autocomplete = 'new-password';
  const b2 = el('input'); b2.type = 'password'; b2.placeholder = 'Repeat it'; b2.autocomplete = 'new-password';
  const msg = el('div', 'msg');
  const set = async (pw) => {
    try {
      dev = await apiJson('/device/password', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ password: pw }) });
      msg.className = 'msg ok'; msg.textContent = pw ? 'password saved — sign in again' : 'password removed';
      setTimeout(() => (pw ? location.reload() : renderSettingsDlg()), 900);
    } catch (e) { msg.className = 'msg err'; msg.textContent = e.message; }
  };
  body.append(el('h3', null, dev.password_set ? 'Change password' : 'Set a password'),
    field('New password', 'Signs out every browser.', a), field('Repeat', '', b2));
  const bt = el('div', 'btns');
  bt.append(btn(dev.password_set ? 'Change' : 'Set password', () => {
    if (a.value.length < 4) { msg.className = 'msg err'; msg.textContent = 'at least 4 characters'; return; }
    if (a.value !== b2.value) { msg.className = 'msg err'; msg.textContent = 'the two passwords differ'; return; }
    set(a.value);
  }, 'primary'));
  if (dev.password_set) {
    bt.append(btn('Remove password', async () => {
      if (await confirmDlg('Remove password', 'Anyone on the same network will be able to open the IDE. Remove the password?', 'Remove')) set('');
    }, 'danger'), btn('Sign out', () => signOut()));
  }
  body.append(bt, msg);
}

/* ---- Device & updates ---- */
function tabSystem(body) {
  if (!needDevice(body)) return;
  const kv = el('div', 'kv');
  const bat = dev.battery >= 0 ? `${dev.battery}%  (${(dev.battery_mv / 1000).toFixed(2)} V${dev.charging ? ', charging' : dev.usb_power ? ', on USB' : ''})` : (dev.usb_power ? 'no battery (USB power)' : '—');
  for (const [k, v] of [['Firmware', `v${dev.version}`], ['Battery', bat], ['Name', `${dev.host}.local`], ['USB', `${dev.usb_mode_now}${dev.usb_link ? ', connected' : ''}`]]) {
    kv.append(el('span', 'k', k), el('span', null, v));
  }
  body.append(kv);
  body.append(el('h3', null, 'Updates'), el('p', 'note', 'Downloads the newest firmware and web IDE from the internet (the Cardputer needs Wi-Fi with internet). A firmware that does not start goes back to the current one by itself.'));
  const u = el('div', 'btns');
  u.append(btn('Check for updates', () => { closeSettings(); checkUpdates(); }, 'primary'), btn('Install firmware from a file…', () => { closeSettings(); updateFirmware(); }));
  body.append(u);
  body.append(el('h3', null, 'Restart'));
  const r = el('div', 'btns');
  r.append(btn('Stop the running app', () => stop()), btn('Reboot', () => { closeSettings(); reboot(); }),
    btn('Reboot to USB serial', async () => {
      if (!(await confirmDlg('Reboot to USB serial', 'Restart with the USB port as a serial port until the next restart (esptool, serial log)? The cable network comes back after that.', 'Reboot'))) return;
      await api('/reboot?usb=serial', { method: 'POST', raw: true }).catch(() => {});
      line('restarting with USB serial for one boot', 'dim');
    }));
  body.append(r);
  body.append(el('h3', null, 'Other'));
  const o = el('div', 'btns');
  o.append(btn('Command palette', () => { closeSettings(); openPalette('>'); }), btn('Open Wi-Fi page', () => window.open('/wifi', '_blank')));
  body.append(o);
}

/* ================= command palette / quick open ================= */

/* ================= commands + key bindings ================= */

// Editor-only helpers
const textTab = () => { const t = activeTab(); return t && t.kind === 'text' ? t : null; };
const onEditor = (fn) => () => { const t = textTab(); if (t) { fn(view); view.focus(); } };
function formatDocument() {
  const t = textTab();
  if (!t) return;
  if (t.ro) return;
  const st = view.state;
  ensureSyntaxTree(st, st.doc.length, 2000);
  const changes = [];
  // tabs -> spaces in leading indentation, trailing whitespace removed
  const unit = ' '.repeat(Math.max(1, +settings.tabSize || 4));
  for (let i = 1; i <= st.doc.lines; i++) {
    const l = st.doc.line(i);
    const lead = /^[ \t]*/.exec(l.text)[0];
    if (lead.includes('\t')) changes.push({ from: l.from, to: l.from + lead.length, insert: lead.replace(/\t/g, unit) });
    const trail = /[ \t]+$/.exec(l.text);
    if (trail && trail.index > lead.length - 1 && trail.index >= lead.length) changes.push({ from: l.from + trail.index, to: l.to });
  }
  if (!st.doc.toString().endsWith('\n')) changes.push({ from: st.doc.length, insert: '\n' });
  view.dispatch({ changes, userEvent: 'format' });
  // C: re-indent from the syntax tree. Python indentation is meaning, so it is left alone.
  if (t.lang === 'c') {
    const ch = indentRange(view.state, 0, view.state.doc.length);
    if (!ch.empty) view.dispatch({ changes: ch, userEvent: 'format' });
  }
  setRun(`formatted ${baseName(t.path)}`);
}
async function gotoLinePrompt() {
  if (!textTab()) return;
  const n = await ask('Go to Line', `1 – ${view.state.doc.lines}`, String(view.state.doc.lineAt(view.state.selection.main.head).number));
  if (n && +n) gotoLine(+n);
}
function cycleTab(d) { if (tabs.length > 1) switchTab((active + d + tabs.length) % tabs.length); }
function zoom(d) {
  settings.fontSize = d ? Math.max(9, Math.min(28, (+settings.fontSize || 13.5) + d)) : DEFAULT_SETTINGS.fontSize;
  applySettings(); saveSettings();
}
function toggleSidebar() { const h = !$('sidebar').hidden; $('sidebar').hidden = h; $('sash').hidden = h; if (h) focusEditor(); }
async function revertFile() {
  const t = textTab();
  if (!t) return;
  syncTab(Object.assign(t, { dirty: false }), await fsRead(t.path));
  localStorage.removeItem('cide.draft:' + t.path);
  renderTabs();
}
async function openAppMain() {
  if (project) openFile(project.main);
}

/* ---- focus areas (nvim-style Ctrl+h/j/k/l) ---- */
function focusArea() {
  const a = document.activeElement;
  if (!a || a === document.body) return 'none';
  if (a.closest('#tree')) return 'explorer';
  if (a.closest('#sidebar')) return 'sidebar';
  if (a.closest('#panel')) return 'panel';
  if (a.closest('#editorwrap')) return 'editor';
  return 'other';
}
function focusEditor() {
  const t = activeTab();
  if (t && t.kind === 'text') view.focus();
  else ($('viewer').hidden ? $('welcome') : $('viewer')).focus();
}
async function focusExplorer() {
  if ($('sidebar').hidden || $('view-explorer').hidden) showView('explorer');
  const rows = [...document.querySelectorAll('#tree .row')].map((r) => r.dataset.path);
  if (!selected || !rows.includes(selected)) {
    const t = activeTab();
    if (t && t.path.startsWith('/') && nodes.get(t.path)) await revealInTree(t.path);
    else selected = rows[0] || null;
    renderTree();
  }
  $('tree').focus();
  scrollSel();
}
function focusPanel() {
  togglePanel(true);
  ({ screen: $('scr-canvas'), python: $('py-in') }[activePanel] || $('p-' + activePanel)).focus();
}
const focusLeft = () => { if (focusArea() !== 'explorer') focusExplorer(); };
const focusRight = () => { const a = focusArea(); if (a === 'explorer' || a === 'sidebar' || a === 'panel' || a === 'none') focusEditor(); };
const focusDown = () => focusPanel();
const focusUp = () => { if (focusArea() === 'panel' || focusArea() === 'none') focusEditor(); };

/* ---- explorer (nvim-tree keys) ---- */
const treeRows = () => [...document.querySelectorAll('#tree .row')].map((r) => r.dataset.path);
function scrollSel() {
  const row = selected && document.querySelector(`#tree .row[data-path="${CSS.escape(selected)}"]`);
  if (row) row.scrollIntoView({ block: 'nearest' });
}
function treeMove(d) {
  const rows = treeRows();
  if (!rows.length) return;
  const i = rows.indexOf(selected);
  selected = rows[Math.max(0, Math.min(rows.length - 1, i < 0 ? 0 : i + d))];
  renderTree(); scrollSel();
}
const treeTo = (end) => { const rows = treeRows(); if (rows.length) { selected = end ? rows[rows.length - 1] : rows[0]; renderTree(); scrollSel(); } };
const selNode = () => selected && nodes.get(selected);
async function treeOpen() {
  const n = selNode();
  if (!n) return;
  if (n.dir) await expand(n.path, !n.open); else openFile(n.path);
}
async function treeOpenKeepFocus() {
  const n = selNode();
  if (!n) return;
  if (n.dir) await expand(n.path, !n.open);
  else { await openFile(n.path); setTimeout(() => $('tree').focus(), 20); }   // after switchTab's own focus
}
async function treeClose() {
  const n = selNode();
  if (!n) return;
  if (n.dir && n.open) return expand(n.path, false);
  const parent = parentOf(n.path);
  if (parent !== '/') { selected = parent; await expand(parent, false); scrollSel(); }
}
function treeParent() { const n = selNode(); if (n && parentOf(n.path) !== '/') { selected = parentOf(n.path); renderTree(); scrollSel(); } }
function collapseAll() { for (const n of nodes.values()) if (n.path !== '/') n.open = false; if (selected) selected = '/' + selected.split('/')[1]; renderTree(); }
async function refreshAll() { for (const [p, n] of nodes) if (n.dir && n.children) await loadDir(p); renderTree(); await refreshProjects(); }
const copy = (text) => { navigator.clipboard.writeText(text); setRun(`copied ${text}`); };

/* ---- panel ---- */
let probSel = -1;
function panelMove(d) {
  const box = $('p-' + activePanel);
  if (activePanel === 'problems') {
    const rows = box.querySelectorAll('.prob');
    if (!rows.length) return;
    probSel = Math.max(0, Math.min(rows.length - 1, probSel + d));
    rows.forEach((r, i) => r.classList.toggle('sel', i === probSel));
    rows[probSel].scrollIntoView({ block: 'nearest' });
  } else box.scrollTop += d * 40;
}
function panelEdge(end) {
  const box = $('p-' + activePanel);
  if (activePanel === 'problems') { probSel = end ? 1e9 : -1; panelMove(end ? 0 : 1); } else box.scrollTop = end ? box.scrollHeight : 0;
}
function panelOpen() { if (activePanel === 'problems' && probSel >= 0) { const d = problems[probSel]; if (d && d.path) openFile(d.path, { line: d.line }); } }
function panelCycle(d) { const ps = ['output', 'problems', 'devlog', 'python', 'screen']; showPanel(ps[(ps.indexOf(activePanel) + d + ps.length) % ps.length]); focusPanel(); }
function panelClose() { togglePanel(false); focusEditor(); }
function clearPanel() { if (activePanel !== 'problems') $('p-' + activePanel).textContent = ''; }

// id, label (palette), run, when, default keys.   "mod" = ⌘ on macOS, Ctrl elsewhere.
const C = (id, label, run, keys = [], when = 'global') => ({ id, label, run, keys, when });
const COMMANDS = [
  // build & run
  C('app.run', 'Run: Build & Run App (not installed)', () => run(), ['mod+enter', 'f5']),
  C('app.runOnly', 'Run: Run Without Building', () => run({ rebuild: false }), ['mod+shift+enter', 'ctrl+f5']),
  C('app.build', 'Run: Build App (compile and check only)', () => build(), ['mod+b']),
  C('app.install', 'App: Install on Cardputer (Apps screen)', () => installApp()),
  C('app.uninstall', 'App: Remove from Cardputer', () => uninstallApp()),
  C('app.stop', 'Run: Stop App', () => stop(), ['shift+f5', 'mod+.']),
  C('app.restart', 'Run: Restart App', () => restart(), ['mod+shift+f5']),
  C('app.new', 'App: New App…', () => newApp(), ['mod+alt+n']),
  C('app.delete', 'App: Delete App…', () => project && deleteProject(project.dir)),
  C('app.goto', 'App: Go to Project…', () => openPalette('@'), ['mod+alt+p']),
  C('app.json', 'App: Open app.json', () => project && openFile(join(project.dir, APP_JSON))),
  C('editor.gotoDef', 'Go to Definition', () => gotoDefinition(), ['f12']),
  C('editor.jumpBack', 'Go Back (jump list)', () => jumpBack(), ['alt+left']),
  C('editor.jumpForward', 'Go Forward (jump list)', () => jumpForward(), ['alt+right']),
  C('vim.jumpBack', 'Vim: Jump Back (Ctrl+O)', () => jumpBack(), ['ctrl+o', 'ctrl+t'], 'vim'),
  C('vim.jumpForward', 'Vim: Jump Forward (Ctrl+I)', () => jumpForward(), ['ctrl+i'], 'vim'),
  C('vim.info', 'Vim: Show Info Under Cursor (<leader> h)', () => showInfoAtCursor(), ['leader h', 'shift+k'], 'vim'),
  C('vim.format', 'Vim: Format Document (<leader> l)', () => formatDocument(), ['leader l'], 'vim'),
  C('editor.info', 'Show Info Under Cursor', () => showInfoAtCursor(), ['mod+k mod+i']),
  C('editor.addIncludes', 'Edit: Add Missing #includes', () => addMissingIncludes(), ['mod+alt+i']),
  C('tutorials.restore', 'Tutorials: Restore Originals', () => restoreTutorials()),
  C('app.openMain', 'App: Open Start File', () => openAppMain(), ['mod+alt+m']),
  // files
  C('file.save', 'File: Save', () => saveTab(activeTab()), ['mod+s']),
  C('file.saveAll', 'File: Save All', () => saveAll(), ['mod+alt+s']),
  C('file.revert', 'File: Revert File', () => revertFile()),
  C('file.unlock', 'File: Allow Editing (read-only file)', () => unlockTab()),
  C('file.new', 'File: New File…', () => newFile(selectedDir()), ['mod+alt+f']),
  C('file.newFolder', 'File: New Folder…', () => newFolder(selectedDir())),
  C('file.upload', 'File: Upload Files…', () => pickUpload(selectedDir()), ['mod+alt+u']),
  C('file.close', 'File: Close Editor', () => closeTab(activeTab()), ['mod+w', 'alt+w']),
  C('file.quickOpen', 'Go to File…', () => openPalette(''), ['mod+p']),
  C('editor.nextTab', 'View: Next Editor Tab', () => cycleTab(1), ['mod+alt+arrowright', 'ctrl+pagedown']),
  C('editor.prevTab', 'View: Previous Editor Tab', () => cycleTab(-1), ['mod+alt+arrowleft', 'ctrl+pageup']),
  // editing
  C('editor.format', 'Edit: Format Document', formatDocument, ['shift+alt+f']),
  C('editor.trim', 'Edit: Trim Trailing Whitespace', onEditor((v) => deleteTrailingWhitespace(v))),
  C('editor.comment', 'Edit: Toggle Line Comment', onEditor((v) => toggleComment(v)), ['mod+/']),
  C('editor.gotoLine', 'Go to Line…', () => gotoLinePrompt(), ['ctrl+g']),
  C('editor.find', 'Edit: Find / Replace', onEditor((v) => openSearchPanel(v)), ['mod+f']),
  C('editor.foldAll', 'Edit: Fold All', onEditor((v) => foldAll(v)), ['mod+k mod+0']),
  C('editor.unfoldAll', 'Edit: Unfold All', onEditor((v) => unfoldAll(v)), ['mod+k mod+j']),
  C('editor.undo', 'Edit: Undo', onEditor((v) => undo(v))),
  // view
  C('palette', 'Show All Commands', () => openPalette('>'), ['mod+shift+p', 'f1']),
  C('view.explorer', 'View: Focus Explorer', () => focusExplorer(), ['mod+shift+e']),
  C('view.device', 'View: Device', () => showView('device')),
  C('view.sidebar', 'View: Toggle Side Bar', () => toggleSidebar(), ['mod+alt+b']),
  C('view.panel', 'View: Toggle Panel', () => togglePanel(), ['mod+j']),
  C('view.output', 'View: Output', () => showPanel('output'), ['mod+shift+u']),
  C('view.problems', 'View: Problems', () => showPanel('problems'), ['mod+shift+m']),
  C('view.devlog', 'View: Device Log', () => showPanel('devlog'), ['mod+shift+y']),
  C('view.screen', 'View: Cardputer Screen', () => { showPanel('screen'); focusPanel(); }),
  C('view.python', 'View: Python REPL', () => { showPanel('python'); focusPanel(); }),
  C('view.csvChart', 'View: Open CSV as Chart', () => csvAsChart()),
  C('view.clearOutput', 'View: Clear Output', () => clearPanel()),
  C('view.uiBigger', 'View: Zoom In (whole IDE, this browser)', () => stepUiScale(1), ['mod+=']),
  C('view.uiSmaller', 'View: Zoom Out (whole IDE, this browser)', () => stepUiScale(-1), ['mod+-']),
  C('view.uiReset', 'View: Reset Zoom', () => stepUiScale(0), ['mod+0']),
  C('view.zoomIn', 'View: Editor Font Bigger', () => zoom(1)),
  C('view.zoomOut', 'View: Editor Font Smaller', () => zoom(-1)),
  C('view.zoomReset', 'View: Reset Editor Font', () => zoom(0)),
  // focus (vim mode, like nvim window moves)
  C('focus.left', 'Focus: Explorer (left)', focusLeft, ['ctrl+h', 'ctrl+w h'], 'vim'),
  C('focus.down', 'Focus: Panel (below)', focusDown, ['ctrl+j', 'ctrl+w j'], 'vim'),
  C('focus.up', 'Focus: Editor (above)', focusUp, ['ctrl+k', 'ctrl+w k'], 'vim'),
  C('focus.right', 'Focus: Editor (right)', focusRight, ['ctrl+l', 'ctrl+w l'], 'vim'),
  C('vim.nextTab', 'Vim: Next Editor Tab', () => cycleTab(1), ['shift+l'], 'vim'),
  C('vim.prevTab', 'Vim: Previous Editor Tab', () => cycleTab(-1), ['shift+h'], 'vim'),
  C('vim.closeTab', 'Vim: Close Editor Tab', () => closeTab(activeTab()), ['shift+t'], 'vim'),
  // explorer (when focused) — nvim-tree style
  C('tree.down', 'Explorer: Down', () => treeMove(1), ['j', 'arrowdown'], 'explorer'),
  C('tree.up', 'Explorer: Up', () => treeMove(-1), ['k', 'arrowup'], 'explorer'),
  C('tree.open', 'Explorer: Open / Toggle Folder', treeOpen, ['l', 'enter', 'o'], 'explorer'),
  C('tree.preview', 'Explorer: Open, Keep Focus', treeOpenKeepFocus, ['tab'], 'explorer'),
  C('tree.close', 'Explorer: Close Folder', treeClose, ['h', 'arrowleft', 'backspace'], 'explorer'),
  C('tree.expand', 'Explorer: Expand Folder', () => { const n = selNode(); if (n && n.dir) expand(n.path, true); }, ['arrowright'], 'explorer'),
  C('tree.parent', 'Explorer: Go to Parent', treeParent, ['shift+p'], 'explorer'),
  C('tree.top', 'Explorer: First Item', () => treeTo(false), ['g g', 'home'], 'explorer'),
  C('tree.bottom', 'Explorer: Last Item', () => treeTo(true), ['shift+g', 'end'], 'explorer'),
  C('tree.new', 'Explorer: New File (end with / for folder)', () => newFile(selectedDir()), ['a'], 'explorer'),
  C('tree.newFolder', 'Explorer: New Folder', () => newFolder(selectedDir()), ['shift+a'], 'explorer'),
  C('tree.rename', 'Explorer: Rename', () => selected && renamePath(selected), ['r', 'f2'], 'explorer'),
  C('tree.delete', 'Explorer: Delete', () => selected && deletePath(selected), ['d', 'delete', 'mod+backspace'], 'explorer'),
  C('tree.upload', 'Explorer: Upload Files Here', () => pickUpload(selectedDir()), ['u'], 'explorer'),
  C('tree.download', 'Explorer: Download File', () => { const n = selNode(); if (n && !n.dir) download(n.path); }, ['shift+d'], 'explorer'),
  C('tree.copyName', 'Explorer: Copy Name', () => selected && copy(baseName(selected)), ['y'], 'explorer'),
  C('tree.copyPath', 'Explorer: Copy Path', () => selected && copy(selected), ['shift+y', 'g y'], 'explorer'),
  C('tree.refresh', 'Explorer: Refresh', refreshAll, ['shift+r'], 'explorer'),
  C('tree.collapseAll', 'Explorer: Collapse All', collapseAll, ['shift+w'], 'explorer'),
  C('tree.runApp', 'Explorer: Build & Run This App (not installed)', async () => { const a = selected && await projectOf(nodes.get(selected)?.dir ? join(selected, '_') : selected); if (a) { project = a; renderProject(); run(); } }, ['shift+enter'], 'explorer'),
  C('tree.quit', 'Explorer: Back to Editor', () => focusEditor(), ['q', 'escape'], 'explorer'),
  // panel (when focused)
  C('panel.down', 'Panel: Down / Scroll', () => panelMove(1), ['j', 'arrowdown'], 'panel'),
  C('panel.up', 'Panel: Up / Scroll', () => panelMove(-1), ['k', 'arrowup'], 'panel'),
  C('panel.top', 'Panel: Top', () => panelEdge(false), ['g g', 'home'], 'panel'),
  C('panel.bottom', 'Panel: Bottom', () => panelEdge(true), ['shift+g', 'end'], 'panel'),
  C('panel.open', 'Panel: Open Problem', panelOpen, ['enter', 'o'], 'panel'),
  C('panel.next', 'Panel: Next Tab', () => panelCycle(1), [']', 'shift+l'], 'panel'),
  C('panel.prev', 'Panel: Previous Tab', () => panelCycle(-1), ['[', 'shift+h'], 'panel'),
  C('panel.clear', 'Panel: Clear', clearPanel, ['c'], 'panel'),
  C('panel.close', 'Panel: Close', panelClose, ['q', 'escape'], 'panel'),
  // preferences / device
  C('prefs.settings', 'Preferences: Open Settings', () => openSettings(), ['mod+,']),
  C('prefs.keys', 'Preferences: Keyboard Shortcuts', () => openSettings('keys'), ['mod+k mod+s']),
  C('prefs.settingsJson', 'Preferences: Open settings.json', () => openFile(SETTINGS_PATH)),
  C('prefs.vim', 'Preferences: Toggle Vim Mode', () => setVim(!useVim)),
  C('prefs.theme', 'Preferences: Change Theme (dark / light / system)', () => cycleTheme()),
  C('prefs.display', 'Device: Display & Power…', () => openSettings('display')),
  C('prefs.wifi', 'Device: Wi-Fi & Network…', () => openSettings('network')),
  C('prefs.password', 'Device: Web Password…', () => openSettings('security')),
  C('prefs.wrap', 'Preferences: Toggle Word Wrap', () => { settings.wordWrap = !settings.wordWrap; applySettings(); saveSettings(); }, ['alt+z']),
  C('device.reboot', 'Device: Reboot', () => reboot()),
  C('device.checkUpdates', 'Device: Check for Updates', () => checkUpdates()),
  C('device.update', 'Device: Update Firmware from File…', () => updateFirmware()),
  C('device.wifi', 'Device: Wi-Fi Settings', () => window.open('/wifi', '_blank')),
  C('signout', 'Sign Out', () => signOut()),
];
const keys = new Keymap(COMMANDS);
const keymapReady = true;
keys.setOverrides(settings.keybindings);
const keyHint = (id) => { const k = keys.keysFor(id)[0]; return k ? formatKey(k) : ''; };

// True while vim is typing text, selecting, or in the middle of a command (d…, f…, 3…).
function vimBusy() {
  const cm = getCM(view);
  const v = cm && cm.state.vim;
  if (!v) return false;
  const i = v.inputState || {};
  return !!(v.insertMode || v.visualMode || i.operator || i.motion || (i.keyBuffer && i.keyBuffer.length) ||
    (i.prefixRepeat && i.prefixRepeat.length) || i.selectedCharacter);
}
function contextActive(when, e) {
  const area = focusArea();
  const t = e.target;
  const typing = t && (t.tagName === 'INPUT' || t.tagName === 'TEXTAREA' || t.tagName === 'SELECT') && !t.closest('.cm-editor');
  if (when === 'explorer') return area === 'explorer' && !typing;
  if (when === 'panel') return area === 'panel' && !typing;
  if (when === 'vim') return useVim && !typing && !(area === 'editor' && (vimBusy() || $('editor').querySelector('.cm-vim-panel input')));
  return true;
}
document.addEventListener('visibilitychange', () => { if (document.visibilityState === 'visible') pollDevice(); });
document.addEventListener('keydown', (e) => {
  if (!$('modal').hidden || !$('login').hidden || recording) return;
  if (document.activeElement === $('scr-canvas') && !e.metaKey) return;   // the Screen view sends keys to the Cardputer (⌘ shortcuts stay with the IDE)
  if (!$('settings-dlg').hidden) {
    if (e.key === 'Escape') { e.preventDefault(); closeSettings(); }
    return;
  }
  if (!$('palette').hidden && e.target === $('pal-input')) {
    const k = eventKey(e);
    if (!k || !/\b(cmd|ctrl)\+|^f\d/.test(k)) return;   // palette keeps its own keys
  }
  keys.handle(e, (when) => contextActive(when, e), (hint, next) => setRun(!hint ? '' : next && next.length
    ? `${hint} → ${next.map(([k, label]) => `${formatKey(k)} ${label.replace(/^[^:]*: /, '').replace(/\s*\(.*\)$/, '').toLowerCase()}`).join(' · ')}`
    : `(${hint}) waiting for the second key…`));
}, true);
window.addEventListener('beforeunload', (e) => { if (tabs.some((t) => t.dirty)) e.preventDefault(); });

// Vim ex commands and normal-mode keys for tabs
Vim.defineEx('run', 'ru', () => run());
Vim.defineEx('install', 'inst', () => installApp());
Vim.defineEx('stop', 'sto', () => stop());
Vim.defineEx('format', 'form', () => formatDocument());
Vim.defineEx('tabnext', 'tabn', () => cycleTab(1));
Vim.defineEx('tabprevious', 'tabp', () => cycleTab(-1));
Vim.defineAction('cideNextTab', () => cycleTab(1));
Vim.defineAction('cidePrevTab', () => cycleTab(-1));
Vim.mapCommand('gt', 'action', 'cideNextTab', {}, { context: 'normal' });
Vim.mapCommand('gT', 'action', 'cidePrevTab', {}, { context: 'normal' });
Vim.defineAction('cideGotoDef', () => gotoDefinition());
Vim.mapCommand('gd', 'action', 'cideGotoDef', {}, { context: 'normal' });
// Vim's own jumps (G, gg, search, %, marks …) go into the IDE's jump list (Ctrl+O / Ctrl+I)
{
  const g = Vim.getVimGlobalState_ && Vim.getVimGlobalState_();
  if (g && g.jumpList && g.jumpList.add) {
    const add = g.jumpList.add;
    g.jumpList.add = function (cm, oldCur, newCur) {
      const t = activeTab();
      if (t && t.kind === 'text' && !jl.moving && oldCur) pushJump({ path: t.path, sdk: t.sdk, line: oldCur.line + 1, col: oldCur.ch });
      return add.apply(this, arguments);
    };
  }
}

let palItems = [], palSel = 0, palFiles = [], palProjects = [];
const escapeHtml = (s) => s.replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' })[c]);
function fuzzy(text, q) {
  if (!q) return { score: 0, html: escapeHtml(text) };
  const t = text.toLowerCase(), qq = q.toLowerCase();
  let i = 0, score = 0, html = '', last = -2;
  for (let k = 0; k < text.length; k++) {
    if (i < qq.length && t[k] === qq[i]) { html += `<b>${escapeHtml(text[k])}</b>`; score += k === last + 1 ? 2 : 1; last = k; i++; }
    else html += escapeHtml(text[k]);
  }
  return i === qq.length ? { score, html } : null;
}
function renderPalette() {
  const raw = $('pal-input').value;
  const cmd = raw.startsWith('>');
  const projMode = raw.startsWith('@');
  const q = cmd || projMode ? raw.slice(1).trim() : raw.trim();
  const src = projMode ? palProjects.map((x) => ({ label: x.name, desc: `${x.dir.slice(1)} · ${x.lang === 'py' ? 'Python' : 'C'}`, fn: () => { project = x; openFile(x.main); } }))
    : cmd ? COMMANDS.filter((c) => c.when === 'global' || c.when === 'vim').map((c) => ({ label: c.label, fn: c.run, key: keyHint(c.id) }))
    : palFiles.map((p) => ({ label: baseName(p), desc: parentOf(p), fn: () => openFile(p) }));
  palItems = src.map((it) => ({ it, m: fuzzy(it.label, q) })).filter((x) => x.m).sort((a, b) => b.m.score - a.m.score).slice(0, 60);
  palSel = Math.min(palSel, Math.max(0, palItems.length - 1));
  const list = $('pal-list');
  list.innerHTML = '';
  palItems.forEach(({ it, m }, i) => {
    const d = el('div', 'pal-item' + (i === palSel ? ' sel' : ''));
    const l = el('span');
    l.innerHTML = m.html;
    d.append(l);
    if (it.desc) d.append(el('span', 'd', it.desc));
    if (it.key) d.append(el('span', 'k', it.key));
    d.onmousedown = (e) => { e.preventDefault(); palSel = i; palRun(); };
    list.append(d);
  });
  if (!palItems.length) list.append(el('div', 'pal-item d', projMode ? (palProjects.length ? 'No matching projects' : 'Looking for app.json files…') : cmd ? 'No matching commands' : 'No matching files (type > for commands, @ for projects)'));
}
async function listSources() {
  const out = [];
  const walk = async (p, depth) => {
    if (depth > 3) return;
    if (!nodes.get(p).children) await loadDir(p);
    for (const c of nodes.get(p).children || []) {
      const cn = nodes.get(c);
      if (cn.dir) await walk(c, depth + 1); else out.push(c);
    }
  };
  if (nodes.get(SRC)) await walk(SRC, 0);
  if (project && !project.dir.startsWith(SRC + '/') && nodes.get(project.dir)) await walk(project.dir, 1);
  return out;
}
async function openPalette(prefix = '>') {
  $('palette').hidden = false;
  $('pal-input').value = prefix;
  palSel = 0;
  if (prefix === '@') {
    palProjects = [];
    renderPalette();
    $('pal-input').focus();
    palProjects = await findProjects();
  } else palFiles = await listSources();
  renderPalette();
  $('pal-input').focus();
}
function closePalette() { $('palette').hidden = true; }
function palRun() { const x = palItems[palSel]; closePalette(); if (x) x.it.fn(); }
$('pal-input').oninput = () => { palSel = 0; renderPalette(); };
$('pal-input').onkeydown = (e) => {
  if (e.key === 'ArrowDown') { palSel = Math.min(palSel + 1, palItems.length - 1); renderPalette(); }
  else if (e.key === 'ArrowUp') { palSel = Math.max(palSel - 1, 0); renderPalette(); }
  else if (e.key === 'Enter') palRun();
  else if (e.key === 'Escape') closePalette();
  else return;
  e.preventDefault();
};
$('pal-input').onblur = () => setTimeout(closePalette, 120);
$('cmdcenter').onclick = () => openPalette('');
$('sb-info').onclick = () => showInfoAtCursor();
$('sb-def').onclick = () => gotoDefinition();
$('sb-back').onclick = () => jumpBack();
for (const a of document.querySelectorAll('#welcome a[data-cmd]')) {
  a.onclick = () => ({ newApp, palette: () => openPalette('>'), quickOpen: () => openPalette(''), settings: () => openSettings() })[a.dataset.cmd]();
}



/* ================= start ================= */

(async () => {
  applyUiScale();
  applySettings();
  renderTabs();
  setProblems([]);
  try {
    const a = await (await fetch('/auth', { cache: 'no-store' })).json();
    if (a.required && !a.ok) await requireLogin();
  } catch { /* firmware without /auth */ }
  await loadSettings();
  pollDevice();
  setInterval(pollDevice, 4000);
  try {
    await loadDir('/');
    const root = nodes.get('/CardputerIDE');
    if (root) root.open = true;
    if (!nodes.get('/CardputerIDE')) { try { await fsMkdir('/CardputerIDE'); } catch { /* no SD */ } await loadDir('/'); }
    if (nodes.get('/CardputerIDE')) await loadDir('/CardputerIDE');
    if (!nodes.get(SRC)) { try { await fsMkdir(SRC); } catch { /* no SD */ } await loadDir('/CardputerIDE'); }
    const src = nodes.get(SRC);
    if (src) { src.open = true; await loadDir(SRC); }
    const fresh = await ensureTutorials();
    await migrateProjects();
    if (nodes.get(APPS)) await loadDir(APPS);
    renderTree();
    $('sdinfo').textContent = `${(nodes.get('/').children || []).length} items`;
    // the last project (before projects: the last app's folder), else the first tutorial
    const old = localStorage.getItem('cide.app');
    let p = null;
    for (const d of [!fresh && localStorage.getItem('cide.project'), old && `${SRC}/${old}`, old && `${TUT}/${old}`, `${TUT}/01_hello_c`]) {
      if (d && (p = await projectAt(d))) break;
    }
    if (!p) {
      const dir = `${SRC}/hello`;
      try { await fsList(dir); } catch {
        await fsWrite(`${dir}/main.c`, TEMPLATES.hello);
        await fsWrite(join(dir, APP_JSON), `${JSON.stringify({ name: 'hello', id: 'hello', main: 'main.c' }, null, 2)}\n`);
        await loadDir(SRC);
        line('created a first app: hello', 'dim');
      }
      p = await projectAt(dir);
    }
    project = p;
    renderProject();
    if (p) await openFile(p.main);
  } catch (e) {
    line(`cannot reach the device: ${e.message}`, 'err');
  }
})();
