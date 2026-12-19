// CPX web IDE v1: edit a C app, compile it in the browser, upload, run, watch.
import { EditorState, Compartment } from '@codemirror/state';
import { EditorView, keymap, lineNumbers, highlightActiveLine, highlightActiveLineGutter, drawSelection } from '@codemirror/view';
import { defaultKeymap, history, historyKeymap, indentWithTab } from '@codemirror/commands';
import { bracketMatching, indentOnInput, syntaxHighlighting, defaultHighlightStyle, foldGutter } from '@codemirror/language';
import { closeBrackets, closeBracketsKeymap, autocompletion } from '@codemirror/autocomplete';
import { searchKeymap, highlightSelectionMatches } from '@codemirror/search';
import { setDiagnostics, lintGutter } from '@codemirror/lint';
import { cpp } from '@codemirror/lang-cpp';
import { oneDark } from '@codemirror/theme-one-dark';
import { vim, Vim } from '@replit/codemirror-vim';
import { TEMPLATES } from './templates.js';

const $ = (id) => document.getElementById(id);
const NAME_RE = /^[A-Za-z0-9_-]{1,32}$/;

/* ---------- device API ---------- */

const token = new URLSearchParams(location.search).get('token') || localStorage.getItem('cpx.token') || '';
if (token) localStorage.setItem('cpx.token', token);

async function api(path, opts = {}) {
  const headers = { ...(opts.headers || {}) };
  if (token) headers['X-CPX-Token'] = token;
  const r = await fetch(path, { cache: 'no-store', ...opts, headers });
  if (!r.ok && !opts.raw) {
    const text = await r.text().catch(() => '');
    throw new Error(`${opts.method || 'GET'} ${path}: ${r.status} ${text.trim()}`);
  }
  return r;
}
const apiJson = async (path, opts) => (await api(path, opts)).json();

/* ---------- console ---------- */

const con = $('console');
function out(text, cls) {
  const atBottom = con.scrollTop + con.clientHeight >= con.scrollHeight - 8;
  const span = document.createElement('span');
  if (cls) span.className = cls;
  span.textContent = text;
  con.appendChild(span);
  while (con.childNodes.length > 2000) con.removeChild(con.firstChild);
  if (atBottom) con.scrollTop = con.scrollHeight;
}
const line = (text, cls) => out(text + '\n', cls);
$('clear').onclick = () => { con.textContent = ''; };

function setStatus(text, cls = '') {
  const s = $('status');
  s.textContent = text;
  s.className = cls;
}

/* ---------- compiler worker ---------- */

const worker = new Worker('worker.js');
let reqId = 0;
const pending = new Map();
worker.onmessage = (e) => {
  const p = pending.get(e.data.id);
  if (p) { pending.delete(e.data.id); p(e.data); }
};
const ask = (msg) => new Promise((resolve) => {
  const id = ++reqId;
  pending.set(id, resolve);
  worker.postMessage({ ...msg, id });
});
const compilerReady = ask({ type: 'init' }).then((r) => {
  if (r.fatal) { line(`compiler failed to load: ${r.fatal}`, 'err'); return false; }
  line(`compiler ready (${Math.round(r.loadMs)} ms)`, 'dim');
  return true;
});

/* ---------- editor ---------- */

const vimMode = new Compartment();
const useVim = localStorage.getItem('cpx.vim') === '1';
$('vim').checked = useVim;

const view = new EditorView({
  parent: $('editor'),
  state: EditorState.create({
    doc: '',
    extensions: [
      vimMode.of(useVim ? vim() : []),
      lineNumbers(), highlightActiveLineGutter(), foldGutter(), lintGutter(),
      history(), drawSelection(), indentOnInput(), bracketMatching(), closeBrackets(),
      autocompletion(), highlightActiveLine(), highlightSelectionMatches(),
      syntaxHighlighting(defaultHighlightStyle, { fallback: true }),
      cpp(), oneDark,
      EditorState.tabSize.of(4),
      keymap.of([
        { key: 'Mod-s', run: () => { save(); return true; } },
        { key: 'Mod-b', run: () => { build(); return true; } },
        { key: 'Mod-Enter', run: () => { run(); return true; } },
        ...closeBracketsKeymap, ...defaultKeymap, ...searchKeymap, ...historyKeymap, indentWithTab,
      ]),
      EditorView.updateListener.of((u) => {
        if (u.docChanged && current) {
          dirty = true;
          localStorage.setItem(`cpx.draft.${current}`, u.state.doc.toString());
          updateTitle();
        }
      }),
    ],
  }),
});
Vim.defineEx('write', 'w', () => save());
Vim.defineEx('make', 'mak', () => build());
$('vim').onchange = (e) => {
  localStorage.setItem('cpx.vim', e.target.checked ? '1' : '0');
  view.dispatch({ effects: vimMode.reconfigure(e.target.checked ? vim() : []) });
  view.focus();
};

function showDiagnostics(diags) {
  const doc = view.state.doc;
  const list = diags.filter((d) => d.line > 0 && d.line <= doc.lines).map((d) => {
    const l = doc.line(d.line);
    return { from: l.from, to: Math.max(l.from, l.to), severity: d.severity, message: d.message };
  });
  view.dispatch(setDiagnostics(view.state, list));
}

/* ---------- apps ---------- */

let current = null;
let dirty = false;
let apps = [];

function updateTitle() {
  document.title = current ? `${dirty ? '● ' : ''}${current} — CPX` : 'CPX';
  $('dirty').textContent = dirty ? '●' : '';
}

async function refreshApps(select) {
  apps = (await apiJson('/src')).map((a) => a.name).sort();
  const sel = $('app');
  sel.innerHTML = '';
  for (const a of apps) sel.add(new Option(a, a));
  sel.add(new Option('+ new app…', '__new'));
  if (select) sel.value = select;
  else if (current) sel.value = current;
}

async function open(name) {
  if (dirty && current && !confirm(`${current} has unsaved changes. Open ${name} anyway?`)) {
    $('app').value = current;
    return;
  }
  let text = '';
  try {
    text = await (await api(`/src/${name}/main.c`)).text();
  } catch (e) {
    line(`cannot open ${name}: ${e.message}`, 'err');
    return;
  }
  const draft = localStorage.getItem(`cpx.draft.${name}`);
  current = name;
  view.dispatch({ changes: { from: 0, to: view.state.doc.length, insert: text } });
  showDiagnostics([]);
  dirty = false;
  if (draft !== null && draft !== text &&
      confirm(`${name} has unsaved changes from an earlier session. Restore them?`)) {
    view.dispatch({ changes: { from: 0, to: view.state.doc.length, insert: draft } });
  } else {
    localStorage.removeItem(`cpx.draft.${name}`);
    dirty = false;
  }
  localStorage.setItem('cpx.last', name);
  $('app').value = name;
  updateTitle();
  view.focus();
}

async function newApp() {
  const name = prompt('New app name (letters, numbers, _ and -):', 'blink');
  if (!name) { $('app').value = current || ''; return; }
  if (!NAME_RE.test(name)) { alert('Use 1-32 letters, numbers, _ or -'); $('app').value = current || ''; return; }
  if (apps.includes(name)) { await open(name); return; }
  const kind = prompt('Template: hello, blink or empty', name === 'blink' ? 'blink' : 'hello');
  const src = TEMPLATES[kind] || TEMPLATES.hello;
  await api(`/src/${name}/main.c`, { method: 'PUT', body: src });
  dirty = false;
  await refreshApps(name);
  await open(name);
  line(`created ${name} (${TEMPLATES[kind] ? kind : 'hello'} template)`, 'dim');
}

$('app').onchange = (e) => (e.target.value === '__new' ? newApp() : open(e.target.value));

async function save() {
  if (!current) return false;
  const src = view.state.doc.toString();
  try {
    await api(`/src/${current}/main.c`, { method: 'PUT', body: src });
    dirty = false;
    localStorage.removeItem(`cpx.draft.${current}`);
    updateTitle();
    setStatus(`saved ${current}/main.c`, 'ok');
    return true;
  } catch (e) {
    setStatus('save failed', 'err');
    line(e.message, 'err');
    return false;
  }
}

/* ---------- build / run ---------- */

let busy = false;
function setBusy(b) {
  busy = b;
  for (const id of ['save', 'build', 'run']) $(id).disabled = b;
}

async function build() {
  if (!current || busy) return null;
  setBusy(true);
  try {
    if (!(await compilerReady)) return null;
    setStatus('compiling…');
    const r = await ask({ type: 'compile', app: current, source: view.state.doc.toString() });
    if (r.fatal) { line(r.fatal, 'err'); setStatus('compiler error', 'err'); return null; }
    showDiagnostics(r.diagnostics);
    for (const d of r.diagnostics) {
      line(`main.c:${d.line}: ${d.severity}: ${d.message}`, d.severity === 'error' ? 'err' : 'warn');
    }
    if (!r.ok) {
      setStatus(`build failed (${r.diagnostics.filter((d) => d.severity === 'error').length} error)`, 'err');
      return null;
    }
    line(`built ${current}.wasm: ${r.wasm.length} bytes in ${Math.round(r.ms)} ms`, 'ok');
    setStatus(`built ${current} (${r.wasm.length} B)`, 'ok');
    return r.wasm;
  } finally {
    setBusy(false);
  }
}

let follow = null;   // running log follower

async function run() {
  if (!current || busy || follow) return;
  if (dirty && !(await save())) return;
  const wasm = await build();
  if (!wasm) return;
  setBusy(true);
  try {
    setStatus('uploading…');
    await api(`/apps/${current}?type=wasm`, { method: 'PUT', body: wasm });
    const info = await apiJson('/info');
    let since = info.log_end;
    const r = await api(`/run/${current}`, { method: 'POST', raw: true });
    if (r.status === 409) { line('another app is running — press Stop first', 'err'); setStatus('busy', 'err'); return; }
    if (!r.ok) throw new Error(`run: ${r.status} ${await r.text()}`);
    const { run_id } = await r.json();
    line(`--- run ${current} ---`, 'dim');
    setStatus(`running ${current}…`, 'run');
    $('stop').disabled = false;
    follow = { runId: run_id, stopAsked: 0 };
    while (follow) {
      const lr = await api(`/log?since=${since}`);
      const text = await lr.text();
      since = +lr.headers.get('X-Next') || since;
      if (text) out(text);
      const done = +lr.headers.get('X-Done-Id');
      if (done >= run_id) {
        const exit = +lr.headers.get('X-Exit');
        const st = await apiJson('/info');
        if (follow.stopAsked || st.last_err === -140) {        // -ECANCELED: stopped by user
          setStatus(`${current} stopped`, 'warn');
        } else if (st.last_err !== 0) {
          setStatus(`${current} failed (see console)`, 'err');
        } else {
          setStatus(`${current} exited with ${exit}`, exit ? 'warn' : 'ok');
        }
        break;
      }
      if (follow.stopAsked && Date.now() - follow.stopAsked > 4000) {
        line('the app does not stop. Use Reboot to restart the device.', 'err');
        $('reboot').hidden = false;
        follow.stopAsked = Date.now() + 1e9;
      }
      if (!text) await new Promise((res) => setTimeout(res, 300));
    }
  } catch (e) {
    line(e.message, 'err');
    setStatus('run failed', 'err');
  } finally {
    follow = null;
    $('stop').disabled = true;
    setBusy(false);
  }
}

async function stop() {
  if (!follow) return;
  follow.stopAsked = Date.now();
  setStatus('stopping…');
  await api('/stop', { method: 'POST' }).catch((e) => line(e.message, 'err'));
}

async function reboot() {
  if (!confirm('Restart the device?')) return;
  await api('/reboot', { method: 'POST', raw: true }).catch(() => {});
  $('reboot').hidden = true;
  line('device restarting…', 'dim');
}

$('save').onclick = save;
$('build').onclick = build;
$('run').onclick = run;
$('stop').onclick = stop;
$('reboot').onclick = reboot;
window.addEventListener('beforeunload', (e) => { if (dirty) e.preventDefault(); });

/* ---------- device status ---------- */

async function pollDevice() {
  try {
    const i = await apiJson('/info');
    $('device').textContent = `● ${i.ip || location.host}  ${i.version}  heap ${Math.round(i.heap / 1024)}K`;
    $('device').className = 'online';
  } catch {
    $('device').textContent = '● offline';
    $('device').className = 'offline';
  }
}
setInterval(pollDevice, 5000);

/* ---------- start ---------- */

(async () => {
  pollDevice();
  try {
    await refreshApps();
    if (!apps.length) {
      await api('/src/hello/main.c', { method: 'PUT', body: TEMPLATES.hello });
      await refreshApps('hello');
      line('created a first app: hello', 'dim');
    }
    const last = localStorage.getItem('cpx.last');
    await open(apps.includes(last) ? last : apps[0]);
  } catch (e) {
    line(`cannot reach the device: ${e.message}`, 'err');
  }
})();
