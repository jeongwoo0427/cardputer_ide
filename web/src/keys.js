// Key bindings: parsing, display, and a dispatcher with chords and focus contexts.
//
// A binding is a string like "mod+s", "ctrl+h", "ctrl+w h" (two-key chord) or "shift+g".
// "mod" means ⌘ on macOS and Ctrl elsewhere; "leader" is the leader key (settings
// "leader", Space by default), as in "leader h". Letters and digits are read from the
// physical key (event.code), so bindings still work while a Korean IME is active.

export const isMac = /Mac|iPhone|iPad/.test(navigator.platform);

const MOD_ORDER = ['ctrl', 'alt', 'shift', 'cmd'];
const ALIAS = {
  control: 'ctrl', ctl: 'ctrl', '⌃': 'ctrl', option: 'alt', opt: 'alt', '⌥': 'alt', '⇧': 'shift',
  meta: 'cmd', command: 'cmd', super: 'cmd', win: 'cmd', '⌘': 'cmd',
  esc: 'escape', return: 'enter', del: 'delete', up: 'arrowup', down: 'arrowdown', left: 'arrowleft', right: 'arrowright',
};
const CODE_KEYS = {
  BracketLeft: '[', BracketRight: ']', Minus: '-', Equal: '=', Period: '.', Comma: ',', Slash: '/',
  Semicolon: ';', Quote: "'", Backquote: '`', Backslash: '\\', Space: 'space',
};

// One key press -> "ctrl+shift+x" (null for a lone modifier).
export function eventKey(e) {
  if (['Shift', 'Control', 'Alt', 'Meta', 'CapsLock', 'Fn'].includes(e.key)) return null;
  let k;
  if (/^Key[A-Z]$/.test(e.code)) k = e.code.slice(3).toLowerCase();
  else if (/^Digit\d$/.test(e.code)) k = e.code.slice(5);
  else if (CODE_KEYS[e.code]) k = CODE_KEYS[e.code];
  else if (e.key === 'Process' || e.key === 'Unidentified') return null;
  else k = e.key === ' ' ? 'space' : e.key.toLowerCase();
  const m = [];
  if (e.ctrlKey) m.push('ctrl');
  if (e.altKey) m.push('alt');
  if (e.shiftKey) m.push('shift');
  if (e.metaKey) m.push('cmd');
  return [...m, k].join('+');
}

let LEADER = 'space';
export function setLeader(k) { LEADER = normPart(String(k || 'space').replace(/^<|>$/g, '')) || 'space'; }

// Canonical form of one chord part.
function normPart(part) {
  if (/^<?leader>?$/i.test(part)) return LEADER;
  const bits = part.toLowerCase().split('+').filter(Boolean).map((b) => ALIAS[b] || b);
  if (!bits.length) return '';
  let key = bits.pop();
  if (key === 'mod') key = isMac ? 'cmd' : 'ctrl';
  const mods = new Set(bits.map((b) => (b === 'mod' ? (isMac ? 'cmd' : 'ctrl') : b)));
  return [...MOD_ORDER.filter((m) => mods.has(m)), key].join('+');
}
export const normalize = (binding) => String(binding).trim().split(/\s+/).map(normPart).filter(Boolean).join(' ');

const SYM = { enter: '↵', escape: 'Esc', arrowup: '↑', arrowdown: '↓', arrowleft: '←', arrowright: '→', backspace: '⌫',
  delete: 'Del', space: 'Space', tab: 'Tab', pageup: 'PgUp', pagedown: 'PgDn', home: 'Home', end: 'End' };
function fmtPart(part) {
  const bits = part.split('+');
  const key = bits.pop();
  const k = SYM[key] || (key.length === 1 ? key.toUpperCase() : key[0].toUpperCase() + key.slice(1));
  if (isMac) return bits.map((b) => ({ ctrl: '⌃', alt: '⌥', shift: '⇧', cmd: '⌘' })[b]).join('') + k;
  return [...bits.map((b) => ({ ctrl: 'Ctrl', alt: 'Alt', shift: 'Shift', cmd: 'Win' })[b]), k].join('+');
}
// "ctrl+w h" -> "⌃W H"
export const formatKey = (binding) => normalize(binding).split(' ').map(fmtPart).join(' ');

// On macOS, store ⌘ as "mod" so a recorded shortcut also works on a PC.
export const portable = (binding) => (isMac ? normalize(binding).replace(/\bcmd\b/g, 'mod') : normalize(binding));

export const WHEN_LABEL = { global: 'Always', vim: 'Vim mode (not insert)', explorer: 'Explorer focused', panel: 'Panel focused' };
const PRIORITY = { explorer: 0, panel: 0, vim: 1, global: 2 };

// commands: [{id, label, run, when, keys: [defaults]}]; overrides: {id: [keys]} (user settings)
export class Keymap {
  constructor(commands) {
    this.commands = commands;
    this.byId = new Map(commands.map((c) => [c.id, c]));
    this.overrides = {};
    this.pending = null;
    this.pendingTimer = 0;
    this.rebuild();
  }
  setOverrides(o) {
    this.overrides = o && typeof o === 'object' ? o : {};
    this.rebuild();
  }
  keysFor(id) {
    const c = this.byId.get(id);
    const o = this.overrides[id];
    return Array.isArray(o) ? o : c ? c.keys || [] : [];
  }
  isCustom(id) { return Array.isArray(this.overrides[id]); }
  rebuild() {
    this.bindings = [];
    for (const c of this.commands) {
      for (const k of this.keysFor(c.id)) {
        const key = normalize(k);
        if (key) this.bindings.push({ key, cmd: c, when: c.when || 'global' });
      }
    }
    this.bindings.sort((a, b) => PRIORITY[a.when] - PRIORITY[b.when]);
  }
  // Other commands that use the same key in a context that can overlap.
  conflicts(id, key) {
    const c = this.byId.get(id);
    const k = normalize(key);
    const overlap = (a, b) => a === b || a === 'global' || b === 'global' || (a === 'vim') !== (b === 'vim');
    return this.bindings.filter((b) => b.cmd.id !== id && overlap(b.when, c.when || 'global') &&
      (b.key === k || b.key.startsWith(k + ' ') || k.startsWith(b.key + ' '))).map((b) => b.cmd);
  }
  // active(when) -> bool decides which contexts apply right now.
  handle(e, active, onPending) {
    const k = eventKey(e);
    if (!k) return false;
    const live = this.bindings.filter((b) => active(b.when));
    if (this.pending) {
      const full = this.pending + ' ' + k;
      this.clearPending(onPending);
      const hit = live.find((b) => b.key === full);
      if (hit) { e.preventDefault(); e.stopPropagation(); hit.cmd.run(); return true; }
      // fall through: treat this key on its own
    }
    const hit = live.find((b) => b.key === k);
    const chord = live.find((b) => b.key.startsWith(k + ' '));
    // A chord in a more specific context (e.g. vim "ctrl+w h") beats a plain global key ("mod+w" on a PC).
    if (hit && !(chord && PRIORITY[chord.when] < PRIORITY[hit.when])) {
      e.preventDefault(); e.stopPropagation(); hit.cmd.run(); return true;
    }
    if (chord) {
      e.preventDefault(); e.stopPropagation();
      this.pending = k;
      // which second keys there are (a which-key list for the status bar)
      const next = live.filter((b) => b.key.startsWith(k + ' ')).map((b) => [b.key.slice(k.length + 1), b.cmd.label]);
      onPending(formatKey(k), next);
      this.pendingTimer = setTimeout(() => this.clearPending(onPending), k === LEADER ? 4000 : 1500);
      return true;
    }
    return false;
  }
  clearPending(onPending) {
    clearTimeout(this.pendingTimer);
    if (this.pending) { this.pending = null; onPending(null); }
  }
}
