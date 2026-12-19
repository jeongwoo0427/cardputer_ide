// CPX web IDE (VS Code style).
// Everything goes through the device's generic API (/fs, /apps, /run, /log,
// /stop, /info, /auth), so IDE features can grow without new firmware.
//   sources: /cpx/src/<app>/  (C: *.c *.h, Python: main.py + modules)
//   builds:  /cpx/apps/<app>.wasm | .py   (one file per app)
import { EditorState, Compartment } from '@codemirror/state';
import { EditorView, keymap, lineNumbers, highlightActiveLine, highlightActiveLineGutter, drawSelection } from '@codemirror/view';
import { defaultKeymap, history, historyKeymap, indentWithTab } from '@codemirror/commands';
import { bracketMatching, indentOnInput, syntaxHighlighting, defaultHighlightStyle, foldGutter } from '@codemirror/language';
import { closeBrackets, closeBracketsKeymap, autocompletion } from '@codemirror/autocomplete';
import { searchKeymap, highlightSelectionMatches } from '@codemirror/search';
import { setDiagnostics, lintGutter } from '@codemirror/lint';
import { cpp } from '@codemirror/lang-cpp';
import { python, pythonLanguage } from '@codemirror/lang-python';
import { oneDark } from '@codemirror/theme-one-dark';
import { vim, Vim } from '@replit/codemirror-vim';
import { TEMPLATES, PY_TEMPLATES } from './templates.js';
import { bundlePython } from './pybundle.js';

const $ = (id) => document.getElementById(id);
const el = (tag, cls, text) => { const e = document.createElement(tag); if (cls) e.className = cls; if (text != null) e.textContent = text; return e; };
const NAME_RE = /^[A-Za-z0-9_-]{1,32}$/;
const SRC = '/cpx/src', APPS = '/cpx/apps';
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
  for (const p of ['output', 'problems', 'devlog']) $('p-' + p).hidden = p !== name;
  activePanel = name;
}
for (const b of document.querySelectorAll('#ptabs button[data-p]')) b.onclick = () => showPanel(b.dataset.p);
$('clear').onclick = () => { if (activePanel !== 'problems') $('p-' + activePanel).textContent = ''; };
$('hidepanel').onclick = () => togglePanel(false);
function togglePanel(show = $('panel').hidden) { $('panel').hidden = !show; $('psash').hidden = !show; }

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
let useVim = localStorage.getItem('cpx.vim') === '1';
const langOf = (path) => {
  const ext = path.split('.').pop().toLowerCase();
  if (['c', 'h'].includes(ext)) return 'c';
  if (ext === 'py') return 'py';
  return 'text';
};
const LANG_NAME = { c: 'C', py: 'Python', text: 'Plain Text' };
const TEXT_EXT = new Set(['c', 'h', 'py', 'txt', 'md', 'json', 'js', 'mjs', 'css', 'html', 'htm', 'csv', 'ini', 'cfg', 'conf',
  'log', 'toml', 'yml', 'yaml', 'example', 'sh', 'xml', 'svg', 'cpp', 'hpp', 'imported', 'gitignore']);
const IMG_EXT = new Set(['png', 'jpg', 'jpeg', 'gif', 'bmp', 'webp', 'ico']);

function extensions(lang) {
  return [
    vimMode.of(useVim ? vim() : []),
    lineNumbers(), highlightActiveLineGutter(), foldGutter(), lintGutter(),
    history(), drawSelection(), indentOnInput(), bracketMatching(), closeBrackets(),
    autocompletion(), highlightActiveLine(), highlightSelectionMatches(),
    syntaxHighlighting(defaultHighlightStyle, { fallback: true }),
    lang === 'c' ? cpp() : lang === 'py' ? python() : [],
    oneDark,
    EditorView.theme({ '&': { backgroundColor: '#1f1f1f' }, '.cm-gutters': { backgroundColor: '#1f1f1f' } }, { dark: true }),
    EditorState.tabSize.of(4),
    keymap.of([...closeBracketsKeymap, ...defaultKeymap, ...searchKeymap, ...historyKeymap, indentWithTab]),
    EditorView.updateListener.of((u) => {
      const t = activeTab();
      if (!t || t.kind !== 'text') return;
      t.state = u.state;
      if (u.docChanged) {
        const dirty = u.state.doc.toString() !== t.saved;
        if (dirty !== t.dirty) { t.dirty = dirty; renderTabs(); }
        if (dirty) localStorage.setItem('cpx.draft:' + t.path, u.state.doc.toString());
        else localStorage.removeItem('cpx.draft:' + t.path);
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
    d.append(fileIcon(baseName(t.path), false), el('span', null, baseName(t.path)));
    if (tabs.filter((o) => baseName(o.path) === baseName(t.path)).length > 1) d.append(el('span', 'hint', parentOf(t.path).split('/').pop()));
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
  $('sb-lang').textContent = t ? LANG_NAME[t.lang] || '' : '';
  if (!t || t.kind !== 'text') $('sb-pos').textContent = '';
  document.title = t ? `${t.dirty ? '● ' : ''}${baseName(t.path)} — CPX` : 'CPX';
}

function switchTab(i) {
  active = i;
  const t = activeTab();
  if (t && t.kind === 'text' && !t.dirty) {
    fsRead(t.path).then((text) => { if (activeTab() === t) syncTab(t, text); }).catch(() => {});
  }
  if (t && t.kind === 'text') {
    view.setState(t.state);
    updatePos(t.state);
    showDiagnosticsFor(t);
    setTimeout(() => view.focus(), 0);
  } else if (t) {
    showViewer(t);
  }
  if (t) {
    const app = appOfPath(t.path);
    if (app) setApp(app);
    revealInTree(t.path);
  }
  renderTabs();
}

async function openFile(path, { line: goLine } = {}) {
  const i = tabs.findIndex((t) => t.path === path);
  if (i >= 0) { switchTab(i); if (goLine) gotoLine(goLine); return; }
  const name = baseName(path);
  const ext = name.includes('.') ? name.split('.').pop().toLowerCase() : '';
  const node = nodes.get(path);
  const size = node ? node.size : 0;
  let kind = 'binary', text = '';
  if (IMG_EXT.has(ext)) kind = 'image';
  else if ((TEXT_EXT.has(ext) || !ext || size < 64 * 1024) && size <= 512 * 1024) {
    try {
      const r = await api(fsUrl(path));
      const buf = new Uint8Array(await r.arrayBuffer());
      if (!buf.includes(0)) { kind = 'text'; text = new TextDecoder().decode(buf); }
    } catch (e) { line(e.message, 'err'); return; }
  }
  const lang = langOf(path);
  const t = { path, kind, lang, size, saved: text, dirty: false, diags: problems.filter((d) => d.path === path) };
  if (kind === 'text') {
    const draft = localStorage.getItem('cpx.draft:' + path);
    let doc = text;
    if (draft !== null && draft !== text &&
        await modal({ title: 'Unsaved changes', body: `${name} has unsaved changes from an earlier session. Restore them?`, ok: 'Restore' })) {
      doc = draft;
    } else localStorage.removeItem('cpx.draft:' + path);
    t.state = EditorState.create({ doc, extensions: extensions(lang) });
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
  v.append(el('h3', null, baseName(t.path)), el('p', null, `${t.path} · ${fmtSize(t.size)}`));
  if (t.kind === 'image') {
    const img = el('img');
    api(fsUrl(t.path)).then((r) => r.blob()).then((b) => { img.src = URL.createObjectURL(b); });
    v.append(img);
  } else {
    v.append(el('p', null, 'This file is not shown in the editor (binary or too large).'));
  }
  const dl = el('button', null, 'Download');
  dl.onclick = () => download(t.path);
  v.append(el('br'), dl);
}

async function closeTab(t) {
  if (!t) return;
  if (t.dirty) {
    const r = await modal({ title: 'Unsaved changes', body: `Save changes to ${baseName(t.path)}?`, ok: 'Save' });
    if (r) { if (!(await saveTab(t))) return; } else localStorage.removeItem('cpx.draft:' + t.path);
  }
  const i = tabs.indexOf(t);
  if (i < 0) return;
  tabs.splice(i, 1);
  if (active >= tabs.length) active = tabs.length - 1;
  else if (i < active) active--;
  if (active >= 0) switchTab(active); else renderTabs();
}

async function saveTab(t) {
  if (!t || t.kind !== 'text') return true;
  const text = (t === activeTab() ? view.state : t.state).doc.toString();
  try {
    await fsWrite(t.path, text);
    t.saved = text;
    t.dirty = false;
    localStorage.removeItem('cpx.draft:' + t.path);
    renderTabs();
    setRun(`saved ${baseName(t.path)}`);
    refreshDir(parentOf(t.path));
    return true;
  } catch (e) { line(e.message, 'err'); return false; }
}
async function saveAll(prefix = '') {
  for (const t of tabs) if (t.dirty && t.path.startsWith(prefix)) if (!(await saveTab(t))) return false;
  return true;
}
function setVim(on) {
  useVim = on;
  localStorage.setItem('cpx.vim', on ? '1' : '0');
  for (const t of tabs) if (t.kind === 'text') t.state = t.state.update({ effects: vimMode.reconfigure(on ? vim() : []) }).state;
  const t = activeTab();
  if (t && t.kind === 'text') view.setState(t.state);
  $('sb-vim').textContent = on ? 'VIM' : 'vim off';
}
$('sb-vim').onclick = () => setVim(!useVim);

/* ================= explorer tree ================= */

const nodes = new Map();    // path -> {path, name, dir, size, children: [paths]|null, open}
let selected = null;
nodes.set('/', { path: '/', name: 'SD', dir: true, children: null, open: true });

function fmtSize(n) { return n < 1024 ? `${n} B` : n < 1048576 ? `${(n / 1024).toFixed(1)} KB` : `${(n / 1048576).toFixed(1)} MB`; }
function fileIcon(name, dir, open) {
  const s = el('span', 'ficon');
  if (dir) { s.textContent = open ? '▾' : '▸'; s.style.color = '#c5c5c5'; s.style.fontSize = '11px'; return s; }
  const ext = name.includes('.') ? name.split('.').pop().toLowerCase() : '';
  const map = { c: ['C', '#519aba'], h: ['h', '#a074c4'], py: ['py', '#ffca28'], wasm: ['wa', '#654ff0'], bin: ['01', '#8b8b8b'],
    elf: ['elf', '#8b8b8b'], gz: ['gz', '#8b8b8b'], json: ['{}', '#cbcb41'], md: ['M', '#519aba'], txt: ['≡', '#bbb'],
    html: ['<>', '#e37933'], js: ['JS', '#cbcb41'], css: ['#', '#519aba'], png: ['▣', '#a074c4'], jpg: ['▣', '#a074c4'] };
  const [t, c] = map[ext] || ['·', '#8b8b8b'];
  s.textContent = t;
  s.style.color = c;
  return s;
}

async function loadDir(path) {
  const n = nodes.get(path);
  if (!n) return;
  try {
    const list = await fsList(path);
    list.sort((a, b) => (b.dir - a.dir) || a.name.localeCompare(b.name));
    const kids = [];
    for (const e of list) {
      const p = join(path, e.name);
      const old = nodes.get(p);
      nodes.set(p, { path: p, name: e.name, dir: e.dir, size: e.size, children: old ? old.children : null, open: old ? old.open : false });
      kids.push(p);
    }
    n.children = kids;
  } catch (e) {
    n.children = [];
    line(e.message, 'err');
  }
}
async function refreshDir(path) {
  const n = nodes.get(path);
  if (n && n.children) { await loadDir(path); renderTree(); renderApps(); }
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
      const row = el('div', 'row' + (p === selected ? ' sel' : ''));
      row.dataset.path = p;
      row.style.paddingLeft = `${8 + depth * 12}px`;
      row.draggable = true;
      row.append(fileIcon(c.name, c.dir, c.open), el('span', 'name', c.name));
      if (!c.dir) row.append(el('span', 'size', fmtSize(c.size)));
      if (c.dir && parentOf(p) === SRC) row.querySelector('.name').style.color = '#e8b46b';
      tree.appendChild(row);
      if (c.dir && c.open) walk(p, depth + 1);
    }
  };
  walk('/', 0);
  tree.scrollTop = scroll;
}

$('tree').addEventListener('click', (e) => {
  const row = e.target.closest('.row');
  if (!row) return;
  const p = row.dataset.path;
  selected = p;
  const n = nodes.get(p);
  if (n.dir) expand(p, !n.open); else { renderTree(); openFile(p); }
});
$('tree').addEventListener('contextmenu', (e) => {
  e.preventDefault();
  const row = e.target.closest('.row');
  const p = row ? row.dataset.path : '/';
  selected = p;
  renderTree();
  treeMenu(p, e.clientX, e.clientY);
});
$('tree').addEventListener('keydown', (e) => {
  if (!selected) return;
  const rows = [...document.querySelectorAll('#tree .row')].map((r) => r.dataset.path);
  const i = rows.indexOf(selected);
  const n = nodes.get(selected);
  if (!n) return;
  if (e.key === 'ArrowDown' && i < rows.length - 1) { selected = rows[i + 1]; renderTree(); }
  else if (e.key === 'ArrowUp' && i > 0) { selected = rows[i - 1]; renderTree(); }
  else if (e.key === 'ArrowRight' && n.dir) expand(selected, true);
  else if (e.key === 'ArrowLeft') { if (n.dir && n.open) expand(selected, false); else { selected = parentOf(selected); renderTree(); } }
  else if (e.key === 'Enter') { if (n.dir) expand(selected, !n.open); else openFile(selected); }
  else if (e.key === 'F2') renamePath(selected);
  else if (e.key === 'Delete' || (isMac && e.key === 'Backspace' && e.metaKey)) deletePath(selected);
  else return;
  e.preventDefault();
});

function treeMenu(p, x, y) {
  const n = nodes.get(p);
  const dir = n.dir ? p : parentOf(p);
  const isApp = n.dir && parentOf(p) === SRC;
  const items = [
    ['New File…', () => newFile(dir)],
    ['New Folder…', () => newFolder(dir)],
    ['Upload Files…', () => pickUpload(dir)],
    '-',
  ];
  if (isApp) items.push(['▶ Run App', () => { setApp(baseName(p)); run(); }], ['Build App', () => { setApp(baseName(p)); build(); }], '-');
  if (!n.dir) items.push(['Open', () => openFile(p)], ['Download', () => download(p)]);
  if (p !== '/') {
    items.push(['Rename…', () => renamePath(p), 'F2'], ['Copy Path', () => navigator.clipboard.writeText(p)], '-');
    if (isApp) items.push(['Delete App…', () => deleteApp(baseName(p)), '', true]);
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
document.addEventListener('mousedown', (e) => { if (!e.target.closest('#ctxmenu')) $('ctxmenu').hidden = true; });

async function newFile(dir) {
  const name = await ask('New File', `in ${dir}`, '');
  if (!name) return;
  const p = join(dir, name);
  try { await fsWrite(p, ''); await loadDir(dir); await expand(dir, true); openFile(p); } catch (e) { line(e.message, 'err'); }
}
async function newFolder(dir) {
  const name = await ask('New Folder', `in ${dir}`, '');
  if (!name) return;
  try { await fsMkdir(join(dir, name)); await loadDir(dir); await expand(dir, true); } catch (e) { line(e.message, 'err'); }
}
async function renamePath(p) {
  const name = await ask('Rename', p, baseName(p));
  if (!name || name === baseName(p)) return;
  const to = join(parentOf(p), name);
  try {
    await fsMove(p, to);
    for (const t of tabs) if (t.path === p || t.path.startsWith(p + '/')) t.path = to + t.path.slice(p.length);
    await loadDir(parentOf(p));
    selected = to;
    renderTree(); renderTabs();
    if (parentOf(p) === SRC) await loadApps(); else renderApps();
  } catch (e) { line(e.message, 'err'); }
}
async function deletePath(p) {
  const n = nodes.get(p);
  const outside = !p.startsWith('/cpx/') && p !== '/cpx';
  let text = `Delete ${n.dir ? 'folder' : 'file'} "${p}"${n.dir ? ' and everything in it' : ''}? This cannot be undone.`;
  if (outside) text += '\n\nThis is outside the cpx folder (other firmware or Launcher files may live here).';
  if (!(await confirmDlg('Delete', text))) return;
  if (outside && !(await confirmDlg('Really delete?', `"${p}" is outside cpx/. Delete it anyway?`, 'Delete anyway'))) return;
  try {
    await fsDelete(p, n.dir);
    for (const t of [...tabs]) if (t.path === p || t.path.startsWith(p + '/')) { t.dirty = false; await closeTab(t); }
    await loadDir(parentOf(p));
    selected = parentOf(p);
    renderTree();
    if (p.startsWith(SRC + '/') || p.startsWith(APPS)) await loadApps();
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
  if (dir.startsWith('/cpx')) await loadApps();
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
    if (!(await modal({ title: 'Move', body: `Move ${from} to ${dir}?`, ok: 'Move' }))) return;
    try {
      await fsMove(from, to);
      for (const t of tabs) if (t.path === from || t.path.startsWith(from + '/')) t.path = to + t.path.slice(from.length);
      await loadDir(parentOf(from)); await loadDir(dir); renderTree(); renderTabs(); await loadApps();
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
$('refresh').onclick = async () => { for (const [p, n] of nodes) if (n.dir && n.children) await loadDir(p); renderTree(); await loadApps(); };
$('collapse').onclick = () => { for (const n of nodes.values()) if (n.path !== '/') n.open = false; renderTree(); };
function selectedDir() {
  const n = selected && nodes.get(selected);
  return !n ? '/' : n.dir ? n.path : parentOf(n.path);
}

/* ================= apps ================= */

let apps = [];            // [{name, lang}]
let currentApp = localStorage.getItem('cpx.app') || '';
const appOfPath = (p) => (p.startsWith(SRC + '/') ? p.slice(SRC.length + 1).split('/')[0] || null : null);

async function loadApps() {
  if (!nodes.get('/').children) await loadDir('/');
  if (!nodes.get('/cpx')) { try { await fsMkdir('/cpx'); } catch { /* no SD */ } await loadDir('/'); }
  if (!nodes.get('/cpx').children) await loadDir('/cpx');
  if (!nodes.get(SRC)) { try { await fsMkdir(SRC); } catch { /* no SD */ } await loadDir('/cpx'); }
  await loadDir(SRC);
  const list = [];
  for (const p of nodes.get(SRC).children || []) {
    const n = nodes.get(p);
    if (!n.dir || !NAME_RE.test(n.name)) continue;
    await loadDir(p);
    const files = (n.children || []).map(baseName);
    list.push({ name: n.name, lang: files.includes('main.py') && !files.some((f) => f.endsWith('.c')) ? 'py' : 'c' });
  }
  apps = list;
  if (nodes.get(APPS)) await loadDir(APPS);
  renderApps();
}
function renderApps() {
  const sel = $('appsel');
  sel.innerHTML = '';
  for (const a of apps) sel.add(new Option(`${a.name}  (${a.lang === 'py' ? 'Python' : 'C'})`, a.name));
  sel.add(new Option('+ New App…', '__new'));
  if (!apps.some((a) => a.name === currentApp)) currentApp = apps[0] ? apps[0].name : '';
  sel.value = currentApp || '__new';
  const a = apps.find((x) => x.name === currentApp);
  $('sb-app').textContent = a ? `⚙ ${a.name} · ${a.lang === 'py' ? 'Python' : 'C'}` : 'no app';
  const list = $('applist');
  list.innerHTML = '';
  for (const x of apps) {
    const r = el('div', 'approw' + (x.name === currentApp ? ' current' : ''));
    const lg = el('span', 'lang', x.lang === 'py' ? 'py' : 'C');
    lg.style.color = x.lang === 'py' ? '#ffca28' : '#519aba';
    const acts = el('span', 'acts');
    for (const [t, title, fn] of [['▶', 'Run', () => { setApp(x.name); run(); }], ['⚒', 'Build', () => { setApp(x.name); build(); }],
      ['🗑', 'Delete app', () => deleteApp(x.name)]]) {
      const b = el('button', 'ib', t);
      b.title = title;
      b.onclick = (e) => { e.stopPropagation(); fn(); };
      acts.append(b);
    }
    r.append(lg, el('span', null, x.name), acts);
    r.onclick = () => { setApp(x.name); openFile(`${SRC}/${x.name}/${x.lang === 'py' ? 'main.py' : 'main.c'}`); };
    list.append(r);
  }
  const built = $('builtlist');
  built.innerHTML = '';
  const bn = nodes.get(APPS);
  for (const p of (bn && bn.children) || []) {
    const n = nodes.get(p);
    if (n.dir) continue;
    const r = el('div', 'approw');
    r.append(fileIcon(n.name, false), el('span', null, n.name), el('span', 'dim', fmtSize(n.size)));
    r.onclick = () => { showView('explorer'); revealInTree(p); };
    built.append(r);
  }
}
function setApp(name) {
  if (!name || name === currentApp) return;
  currentApp = name;
  localStorage.setItem('cpx.app', name);
  renderApps();
}
$('appsel').onchange = (e) => { if (e.target.value === '__new') { e.target.value = currentApp; newApp(); } else setApp(e.target.value); };
$('newapp2').onclick = () => newApp();

async function newApp() {
  const f = el('div');
  const n = el('input'); n.placeholder = 'blink';
  const lang = el('select'); for (const [v, t] of [['c', 'C (compiled in the browser)'], ['py', 'Python (MicroPython)']]) lang.add(new Option(t, v));
  const tpl = el('select'); for (const t of ['hello', 'blink', 'empty']) tpl.add(new Option(t, t));
  f.append(el('label', null, 'Name (letters, numbers, _ and -)'), n, el('label', null, 'Language'), lang, el('label', null, 'Template'), tpl);
  if (!(await modal({ title: 'New App', body: f, ok: 'Create' }))) return;
  const name = n.value.trim();
  if (!NAME_RE.test(name)) { await modal({ title: 'New App', body: 'Use 1-32 letters, numbers, _ or -.', cancel: false }); return; }
  if (apps.some((a) => a.name === name)) { setApp(name); return; }
  const py = lang.value === 'py';
  const T = py ? PY_TEMPLATES : TEMPLATES;
  const file = `${SRC}/${name}/${py ? 'main.py' : 'main.c'}`;
  try {
    await fsWrite(file, T[tpl.value] || T.hello);
    currentApp = name;
    localStorage.setItem('cpx.app', name);
    await loadApps();
    await openFile(file);
    line(`created ${name} (${py ? 'Python' : 'C'}, ${tpl.value})`, 'dim');
  } catch (e) { line(e.message, 'err'); }
}

async function deleteApp(name) {
  if (!(await confirmDlg('Delete App', `Delete the app "${name}"?\n\nThis removes its sources (cpx/src/${name}) and its build (cpx/apps/${name}.*). This cannot be undone.`))) return;
  const src = `${SRC}/${name}`;
  for (const t of [...tabs]) if (t.path.startsWith(src + '/')) { t.dirty = false; await closeTab(t); }
  try { await fsDelete(src, true); } catch (e) { line(e.message, 'err'); }
  for (const ext of ['wasm', 'py', 'elf']) await api(fsUrl(`${APPS}/${name}.${ext}`), { method: 'DELETE', raw: true });
  line(`deleted app ${name}`, 'dim');
  if (currentApp === name) currentApp = '';
  await loadApps();
  renderTree();
}

/* ================= build / run ================= */

let problems = [];        // [{path, line, severity, message}]
function setProblems(list) {
  problems = list;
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
    return { from: l.from, to: Math.max(l.from, l.to), severity: d.severity, message: d.message };
  });
  view.dispatch(setDiagnostics(view.state, ds));
}
$('sb-problems').onclick = () => showPanel('problems');

let busy = false, follow = null;
function setBusy(b) { busy = b; $('build').disabled = b; $('run').disabled = b || !!follow; }
function setRun(text, cls = '') { const s = $('sb-run'); s.textContent = text; s.className = 'sbi ' + cls; }

async function appSources(name) {
  const dir = `${SRC}/${name}`;
  await loadDir(dir);
  const out = {};
  for (const p of nodes.get(dir).children || []) {
    const n = nodes.get(p);
    if (n.dir || !/\.(c|h|py)$/.test(n.name)) continue;
    const open = tabs.find((t) => t.path === p);
    if (open && open.dirty) {
      out[n.name] = (open === activeTab() ? view.state : open.state).doc.toString();
    } else {
      out[n.name] = await fsRead(p);
      if (open) syncTab(open, out[n.name]);      // changed on the SD card: reload the clean editor
    }
  }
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
async function build() {
  if (busy) return null;
  const app = apps.find((a) => a.name === currentApp);
  if (!app) { newApp(); return null; }
  setBusy(true);
  showPanel('output');
  try {
    if (!(await saveAll(`${SRC}/${app.name}/`))) return null;
    const dir = `${SRC}/${app.name}`;
    const srcs = await appSources(app.name);
    setRun(`building ${app.name}…`);
    if (app.lang === 'py') {
      const py = Object.fromEntries(Object.entries(srcs).filter(([n]) => n.endsWith('.py')));
      const diags = [];
      for (const [name, text] of Object.entries(py)) {          // syntax check in the browser (lezer)
        let count = 0;
        pythonLanguage.parser.parse(text).iterate({ enter(n) {
          if (n.type.isError && count++ < 3) {
            const ln = text.slice(0, n.from).split('\n').length;
            diags.push({ path: `${dir}/${name}`, line: ln, severity: 'warning', message: 'syntax error? (checked in the browser)' });
          }
        } });
      }
      let b;
      try { b = bundlePython(py); } catch (e) { setProblems([{ path: '', line: 0, severity: 'error', message: e.message }]); line(e.message, 'err'); setRun('build failed', 'err'); return null; }
      setProblems(diags);
      line(`built ${app.name}.py: ${b.modules.join(' + ')} (${b.text.length} bytes)`, 'ok');
      setRun(`built ${app.name}`, 'ok');
      return { type: 'py', body: b.text };
    }
    if (!(await compilerReady)) return null;
    const r = await askWorker({ type: 'compile', app: app.name, sources: srcs });
    if (r.fatal) { line(r.fatal, 'err'); setRun('compiler error', 'err'); return null; }
    setProblems(r.diagnostics.map((d) => ({ ...d, path: d.file ? `${dir}/${d.file}` : '' })));
    for (const d of r.diagnostics) line(`${d.file || app.name}${d.line ? ':' + d.line : ''}: ${d.severity}: ${d.message}`, d.severity === 'error' ? 'err' : 'warn');
    if (!r.ok) { setRun('build failed', 'err'); showPanel('problems'); return null; }
    line(`built ${app.name}.wasm: ${r.wasm.length} bytes in ${Math.round(r.ms)} ms`, 'ok');
    setRun(`built ${app.name}`, 'ok');
    return { type: 'wasm', body: r.wasm };
  } catch (e) {
    line(e.message, 'err');
    setRun('build failed', 'err');
    return null;
  } finally { setBusy(false); }
}

// MicroPython traceback -> a problem on the innermost frame
function tracebackProblems(text, app) {
  let last = null, msg = '';
  for (const l of text.split('\n')) {
    const m = /File "([^"]+)", line (\d+)/.exec(l);
    if (m) last = { file: m[1], line: +m[2] };
    if (last && /^\w*(Error|Exception|Interrupt)\b/.test(l.trim())) msg = l.trim();
  }
  if (!last) return [];
  return [{ path: `${SRC}/${app}/${last.file}`, line: last.line, severity: 'error', message: msg || 'error' }];
}

async function run() {
  if (busy || follow) return;
  const app = apps.find((a) => a.name === currentApp);
  const built = await build();
  if (!built) return;
  setBusy(true);
  let runLog = '';
  try {
    setRun('uploading…');
    await api(`/apps/${app.name}?type=${built.type}`, { method: 'PUT', body: built.body });
    const info = await apiJson('/info');
    let since = info.log_end;
    const r = await api(`/run/${app.name}`, { method: 'POST', raw: true });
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
            const p = tracebackProblems(runLog, app.name);
            if (p.length) { setProblems(p); await openFile(p[0].path, { line: p[0].line }); }
          }
        } else setRun(`✓ ${app.name} exited ${exit}`, exit ? 'warn' : 'ok');
        refreshDir(APPS);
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
async function pollDevice() {
  try {
    const i = await apiJson('/info');
    $('sb-device').textContent = `● ${i.host || 'cardputer'} ${i.ip}`;
    $('sb-device').className = 'sbi';
    $('titleinfo').textContent = `v${i.version}  ·  heap ${Math.round(i.heap / 1024)}K`;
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
  }
}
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
async function signOut() { await fetch('/auth/logout', { method: 'POST' }); location.reload(); }

/* ================= activity bar / layout ================= */

function showView(v) {
  for (const b of document.querySelectorAll('#activity button[data-view]')) b.classList.toggle('active', b.dataset.view === v);
  for (const s of ['explorer', 'apps', 'device']) $('view-' + s).hidden = s !== v;
  $('sidebar').hidden = false; $('sash').hidden = false;
  if (v === 'device') pollDevice();
  if (v === 'apps') loadApps();
}
for (const b of document.querySelectorAll('#activity button[data-view]')) {
  b.onclick = () => {
    if (b.classList.contains('active') && !$('sidebar').hidden) { $('sidebar').hidden = true; $('sash').hidden = true; }
    else showView(b.dataset.view);
  };
}
$('settingsbtn').onclick = (e) => {
  const r = e.currentTarget.getBoundingClientRect();
  ctxMenu([['Command Palette…', () => openPalette('>'), `${MOD}⇧P`], ['Toggle Vim Mode', () => setVim(!useVim)], '-',
    ['Wi-Fi Settings', () => window.open('/wifi', '_blank')], ['Sign Out', signOut]], r.right + 4, r.top - 90);
};
function drag(sash, onMove) {
  sash.onmousedown = (e) => {
    e.preventDefault();
    const mv = (ev) => onMove(ev);
    const up = () => { removeEventListener('mousemove', mv); removeEventListener('mouseup', up); };
    addEventListener('mousemove', mv); addEventListener('mouseup', up);
  };
}
drag($('sash'), (e) => { $('sidebar').style.width = Math.max(160, Math.min(600, e.clientX - 48)) + 'px'; });
drag($('psash'), (e) => { $('panel').style.height = Math.max(80, Math.min(innerHeight - 200, innerHeight - e.clientY - 22)) + 'px'; });

/* ================= command palette / quick open ================= */

const COMMANDS = [
  ['Run App', () => run(), `${MOD}↵`],
  ['Build App', () => build(), `${MOD}B`],
  ['Stop App', () => stop()],
  ['New App…', () => newApp()],
  ['Delete App…', () => currentApp && deleteApp(currentApp)],
  ['File: Save', () => saveTab(activeTab()), `${MOD}S`],
  ['File: Save All', () => saveAll(), `${MOD}⌥S`],
  ['File: New File…', () => newFile(selectedDir())],
  ['File: New Folder…', () => newFolder(selectedDir())],
  ['File: Upload Files…', () => pickUpload(selectedDir())],
  ['File: Close Editor', () => closeTab(activeTab()), `${MOD}W`],
  ['Go to File…', () => openPalette(''), `${MOD}P`],
  ['View: Explorer', () => showView('explorer'), `${MOD}⇧E`],
  ['View: Apps', () => showView('apps')],
  ['View: Device', () => showView('device')],
  ['View: Toggle Panel', () => togglePanel(), `${MOD}J`],
  ['View: Output', () => showPanel('output')],
  ['View: Problems', () => showPanel('problems'), `${MOD}⇧M`],
  ['View: Device Log', () => showPanel('devlog')],
  ['Preferences: Toggle Vim Mode', () => setVim(!useVim)],
  ['Device: Reboot', () => reboot()],
  ['Device: Wi-Fi Settings', () => window.open('/wifi', '_blank')],
  ['Sign Out', () => signOut()],
];
let palItems = [], palSel = 0, palFiles = [];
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
  const q = cmd ? raw.slice(1).trim() : raw.trim();
  const src = cmd ? COMMANDS.map(([label, fn, key]) => ({ label, fn, key }))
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
  if (!palItems.length) list.append(el('div', 'pal-item d', cmd ? 'No matching commands' : 'No matching files (type > for commands)'));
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
  return out;
}
async function openPalette(prefix = '>') {
  $('palette').hidden = false;
  $('pal-input').value = prefix;
  palSel = 0;
  palFiles = await listSources();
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
for (const a of document.querySelectorAll('#welcome a[data-cmd]')) {
  a.onclick = () => ({ newApp, palette: () => openPalette('>'), quickOpen: () => openPalette('') })[a.dataset.cmd]();
}

/* ================= global keys ================= */

document.addEventListener('keydown', (e) => {
  if (!$('modal').hidden || !$('login').hidden) return;
  const mod = isMac ? e.metaKey : e.ctrlKey;
  if (!mod) { if (e.key === 'F1') { e.preventDefault(); openPalette('>'); } return; }
  const k = e.key.toLowerCase();
  const act = {
    p: () => openPalette(e.shiftKey ? '>' : ''),
    s: () => (e.altKey ? saveAll() : saveTab(activeTab())),
    b: () => build(),
    enter: () => run(),
    j: () => togglePanel(),
    e: () => e.shiftKey && showView('explorer'),
    m: () => e.shiftKey && showPanel('problems'),
    w: () => closeTab(activeTab()),
  }[k];
  if (act) { e.preventDefault(); act(); }
}, true);
window.addEventListener('beforeunload', (e) => { if (tabs.some((t) => t.dirty)) e.preventDefault(); });

/* ================= start ================= */

(async () => {
  setVim(useVim);
  renderTabs();
  setProblems([]);
  try {
    const a = await (await fetch('/auth', { cache: 'no-store' })).json();
    if (a.required && !a.ok) await requireLogin();
  } catch { /* firmware without /auth */ }
  pollDevice();
  setInterval(pollDevice, 4000);
  try {
    await loadDir('/');
    const cpx = nodes.get('/cpx');
    if (cpx) cpx.open = true;
    await loadApps();
    const src = nodes.get(SRC);
    if (src) src.open = true;
    if (!apps.length) {
      await fsWrite(`${SRC}/hello/main.c`, TEMPLATES.hello);
      currentApp = 'hello';
      await loadApps();
      line('created a first app: hello', 'dim');
    }
    renderTree();
    $('sdinfo').textContent = `${(nodes.get('/').children || []).length} items`;
    const app = apps.find((x) => x.name === currentApp) || apps[0];
    if (app) {
      currentApp = app.name;
      renderApps();
      await openFile(`${SRC}/${app.name}/${app.lang === 'py' ? 'main.py' : 'main.c'}`);
    }
  } catch (e) {
    line(`cannot reach the device: ${e.message}`, 'err');
  }
})();
