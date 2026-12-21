// Symbol index for hover info and go to definition.
//   scanC(text)  -> { symbols, includes }   top-level declarations of a C file or header
//   scanPy(text) -> { symbols, doc }         defs, classes and constants of a .py / .pyi
// A symbol: { name, kind, sig, doc, line, owner? }. kind: function, macro, type, enum,
// field, var (C); function, class, method, const (Python). Lines count from 1.
// Not a compiler: good enough for well-formed headers and app sources.

const ID = /[A-Za-z_]\w*/g;
// split "a, b[3] = {1, 2}, *c" at commas outside brackets -> [[offset, text], ...]
function declarators(s) {
  const out = [];
  let st = 0, d = 0;
  for (let k = 0; k <= s.length; k++) {
    const c = s[k];
    if (c === '(' || c === '[' || c === '{') d++;
    else if (c === ')' || c === ']' || c === '}') d--;
    else if (k === s.length || (c === ',' && d === 0)) { out.push([st, s.slice(st, k)]); st = k + 1; }
  }
  return out;
}
// the declared name of one declarator: "*buf[4] = {0}" -> buf, "(*fn)(int)" -> fn
function declName(d) {
  const fp = /\(\s*\*\s*([A-Za-z_]\w*)\s*\)/.exec(d);
  if (fp) return [fp[1], fp.index + fp[0].indexOf(fp[1])];
  const head = d.split('=')[0].replace(/\[[^\]]*\]/g, (m) => ' '.repeat(m.length)).replace(/:\s*\d+\s*$/, '');
  let m, last = null;
  ID.lastIndex = 0;
  while ((m = ID.exec(head))) last = [m[0], m.index];
  return last;
}
const collapse = (s) => s.replace(/\s+/g, ' ').replace(/\s*([(),;])\s*/g, (m, c) => (c === ',' ? ', ' : c)).trim();

// "/** a\n * b */" -> "a\nb"
export function cleanComment(c) {
  let s = c.startsWith('//') ? c.replace(/^\/\/[\/!]?<?/gm, '') : c.replace(/^\/\*+!?<?/, '').replace(/\*+\/$/, '');
  s = s.split('\n').map((l) => l.replace(/^\s*\*(?!\/)\s?/, '').replace(/^\s*\/\/[\/!]?<?\s?/, '').trim()).join('\n');
  return s.replace(/^\n+|\n+$/g, '');
}

/* ---------------- C ---------------- */

export function scanC(text) {
  const symbols = [], includes = [];
  const n = text.length;
  let i = 0, line = 1;
  let code = '', lines = [];          // statement text (comments removed) and the line of each char
  let comments = [];                  // comments inside the statement: {at, line, text}
  let lead = null;                    // comment block right before the statement: {text, end}
  let last = null;                    // symbols of the statement just finished: {syms, line}
  let depth = 0, paren = 0, skipBody = false;
  const push = (ch) => { code += ch; lines.push(line); };
  const reset = () => { code = ''; lines = []; comments = []; depth = 0; paren = 0; };
  const add = (s) => { symbols.push(s); return s; };
  const lineOf = (at) => lines[Math.min(Math.max(at, 0), lines.length - 1)] || line;
  const docFor = (startLine) => (lead && lead.end >= startLine - 1 ? lead.text : '');

  function finish() {
    const s = code.trim();
    if (s) {
      const start = lineOf(code.length - code.trimStart().length);
      const doc = docFor(start);
      const syms = statement(code, doc);
      last = { syms, line: lines[lines.length - 1] };
    }
    lead = null;
    reset();
  }

  function statement(src, doc) {
    const out = [];
    const s = src.trim();
    const off = src.length - src.trimStart().length;
    const isTypedef = /^typedef\b/.test(s);
    const agg = /^(?:typedef\s+)?(?:struct|union|enum)\b[^;{]*\{/.exec(s);
    if (agg) {
      const kw = /\b(struct|union|enum)\b/.exec(s)[1];
      const open = s.indexOf('{');
      let d = 0, close = -1;
      for (let k = open; k < s.length; k++) { if (s[k] === '{') d++; else if (s[k] === '}' && --d === 0) { close = k; break; } }
      if (close < 0) return out;
      const tag = (/\b(?:struct|union|enum)\s+([A-Za-z_]\w*)/.exec(s.slice(0, open)) || [])[1];
      const after = s.slice(close + 1).replace(/;$/, '');
      const alias = isTypedef ? (after.match(ID) || []).pop() : null;
      const name = alias || tag;
      const body = s.slice(open + 1, close);
      // one member a line, as in the header
      const items = [];
      { let st = 0, d2 = 0;
        for (let k = 0; k <= body.length; k++) {
          const c = body[k];
          if (c === '{' || c === '(') d2++; else if (c === '}' || c === ')') d2--;
          else if (k === body.length || (d2 === 0 && c === (kw === 'enum' ? ',' : ';'))) {
            const it = collapse(body.slice(st, k));
            if (it) items.push(it + (kw === 'enum' ? ',' : ';'));
            st = k + 1;
          }
        } }
      const shown = items.length > 16 ? [...items.slice(0, 15), '…'] : items;
      const shortSig = `${isTypedef ? 'typedef ' : ''}${kw}${tag ? ' ' + tag : ''} {\n    ${shown.join('\n    ')}\n}${alias ? ' ' + alias : ''};`;
      if (name) out.push(add({ name, kind: 'type', sig: shortSig, doc, line: lineOf(off + open) }));
      if (alias && tag && tag !== alias) out.push(add({ name: tag, kind: 'type', sig: `${kw} ${tag}`, doc, line: lineOf(off + open) }));
      // members
      const bodyAt = off + open + 1;
      const parts = [];
      if (kw === 'enum') {
        let st = 0;
        for (let k = 0; k <= body.length; k++) if (k === body.length || body[k] === ',') { parts.push([st, body.slice(st, k)]); st = k + 1; }
        let value = -1;
        for (const [at, p] of parts) {
          const m = /^\s*([A-Za-z_]\w*)\s*(?:=\s*([^]*?))?\s*$/.exec(p);
          if (!m) continue;
          const mat = bodyAt + at + p.indexOf(m[1]);
          const ln = lineOf(mat);
          if (m[2] !== undefined) value = /^-?\d+$/.test(m[2].trim()) ? +m[2].trim() : NaN; else value += 1;
          out.push(add({ name: m[1], kind: 'enum', owner: name, line: ln,
            sig: `${m[1]} = ${m[2] !== undefined ? collapse(m[2]) : Number.isNaN(value) ? '…' : value}`,
            doc: memberDoc(bodyAt + at, mat, ln) }));
        }
      } else {
        let st = 0, d2 = 0;
        for (let k = 0; k < body.length; k++) {
          if (body[k] === '{' || body[k] === '(') d2++; else if (body[k] === '}' || body[k] === ')') d2--;
          else if (body[k] === ';' && d2 === 0) { parts.push([st, body.slice(st, k)]); st = k + 1; }
        }
        for (const [at, p] of parts) {
          for (const [dat, d] of declarators(p)) {
            const nm = declName(d);
            if (!nm || /^(struct|union|enum|const|unsigned|signed)$/.test(nm[0])) continue;
            const mat = bodyAt + at + dat + nm[1];
            const ln = lineOf(mat);
            out.push(add({ name: nm[0], kind: 'field', owner: name, line: ln, sig: collapse(p) + ';', doc: memberDoc(bodyAt + at, mat, ln) }));
          }
        }
      }
      return out;
    }
    if (isTypedef) {
      const fp = /\(\s*\*\s*([A-Za-z_]\w*)\s*\)/.exec(s);
      const name = fp ? fp[1] : (s.replace(/\[[^\]]*\]/g, '').match(ID) || []).pop();
      if (name) out.push(add({ name, kind: 'type', sig: collapse(s.endsWith(';') ? s : s + ';'), doc, line: lineOf(off + s.lastIndexOf(name)) }));
      return out;
    }
    const body = s.replace(/;$/, '');
    // a function: the first '(' at depth 0, unless it is a pointer declarator "(*name)"
    const p = body.indexOf('(');
    if (p > 0 && !/^\(\s*\*/.test(body.slice(p)) && !/=/.test(body.slice(0, p))) {
      const name = (body.slice(0, p).match(ID) || []).pop();
      if (name && !/^(if|while|for|switch|return|sizeof)$/.test(name)) {
        const sig = collapse(body.replace(/\b(extern|CIDE_IMPORT\([^)]*\))\s*/g, '')) + ';';
        out.push(add({ name, kind: 'function', sig, doc, line: lineOf(off + body.slice(0, p).lastIndexOf(name)) }));
      }
      return out;
    }
    const sig = collapse(body.replace(/=[^,]*?(?=,|$)/g, (m) => (m.length > 40 ? '= …' : m))) + ';';
    for (const [dat, d] of declarators(body)) {
      const nm = declName(d);
      if (!nm || /^(struct|union|enum|const|int|char|void|unsigned|signed)$/.test(nm[0])) continue;
      out.push(add({ name: nm[0], kind: 'var', sig, doc, line: lineOf(off + dat + nm[1]) }));
    }
    return out;
  }

  // doc for an enum constant / struct field: a comment on its own line(s) before it,
  // or a comment after it on the same line
  function memberDoc(partAt, nameAt, ln) {
    const trail = comments.find((c) => c.line === ln && c.at >= nameAt);
    if (trail) return cleanComment(trail.text);
    const before = comments.filter((c) => c.at >= partAt && c.at <= nameAt && c.line < ln);
    return before.map((c) => cleanComment(c.text)).join('\n');
  }

  while (i < n) {
    const ch = text[i];
    // comments
    if (ch === '/' && (text[i + 1] === '*' || text[i + 1] === '/')) {
      const block = text[i + 1] === '*';
      const end = block ? text.indexOf('*/', i + 2) : text.indexOf('\n', i);
      const stop = end < 0 ? n : block ? end + 2 : end;
      const c = text.slice(i, stop);
      const startLine = line;
      for (let k = i; k < stop; k++) if (text[k] === '\n') line++;
      i = stop;
      if (skipBody) continue;
      if (code.trim()) {
        comments.push({ at: code.length, line: startLine, text: c });
      } else if (last && startLine === last.line && last.syms.length && !last.syms[0].doc) {
        last.syms[0].doc = cleanComment(c);             // "int f(void); // what f does"
      } else {
        const t = cleanComment(c);
        lead = lead && lead.end >= startLine - 1 && !block && c.startsWith('//') ? { text: lead.text + '\n' + t, end: line } : { text: t, end: line };
      }
      continue;
    }
    // preprocessor lines
    if (ch === '#' && !code.trim() && !skipBody) {
      let k = i, txt = '';
      const startLine = line;
      while (k < n && text[k] !== '\n') {
        if (text[k] === '\\' && text[k + 1] === '\n') { txt += ' '; k += 2; line++; continue; }
        if (text[k] === '/' && text[k + 1] === '*') {
          const e = text.indexOf('*/', k + 2), stop = e < 0 ? n : e + 2;
          if (txt.trim() && !txt.includes('\0')) txt += '\0' + text.slice(k, stop);   // "#define X 1  /*!< doc */"
          for (let q = k; q < stop; q++) if (text[q] === '\n') line++;
          k = stop; continue;
        }
        if (text[k] === '/' && text[k + 1] === '/') { const tail = text.slice(k, text.indexOf('\n', k) < 0 ? n : text.indexOf('\n', k)); if (!txt.includes('\0')) txt += '\0' + tail; k += tail.length; continue; }
        txt += text[k++];
      }
      i = k;
      const [dir, tail] = txt.split('\0');
      const inc = /^#\s*include\s*([<"])([^>"]+)[>"]/.exec(dir);
      if (inc) includes.push({ name: inc[2], system: inc[1] === '<', line: startLine });
      const def = /^#\s*define\s+([A-Za-z_]\w*)(\([^)]*\))?\s*(.*)$/.exec(dir.trim());
      if (def && !/^_+[A-Z_]*_H_*$|_H$/.test(def[1]) || (def && def[3])) {
        const sig = `#define ${def[1]}${def[2] || ''}${def[3] ? ' ' + collapse(def[3]) : ''}`;
        const doc = tail ? cleanComment(tail) : docFor(startLine);
        const s = add({ name: def[1], kind: 'macro', sig: sig.length > 200 ? sig.slice(0, 200) + ' …' : sig, doc, line: startLine });
        last = { syms: [s], line: startLine };
      }
      lead = null;
      continue;
    }
    if (ch === '\n') { line++; if (!skipBody && code) push(ch); i++; continue; }
    // strings and characters
    if (ch === '"' || ch === "'") {
      let k = i + 1;
      while (k < n && text[k] !== ch && text[k] !== '\n') k += text[k] === '\\' ? 2 : 1;
      if (!skipBody) for (let q = i; q <= k && q < n; q++) push(text[q]);
      i = k + 1;
      continue;
    }
    i++;
    if (skipBody) {
      if (ch === '{') depth++;
      else if (ch === '}' && --depth === 0) { skipBody = false; lead = null; reset(); }
      continue;
    }
    if (ch === '(') paren++;
    else if (ch === ')') paren--;
    if (ch === '{' && paren === 0) {
      const s = code.trim();
      if (depth === 0 && /^extern\s+"C"$/.test(s)) { reset(); continue; }
      if (depth === 0 && /\)\s*(?:const\s*)?$/.test(s) && !/^(typedef|struct|union|enum)\b/.test(s) && !/=/.test(s)) {
        // a function definition: record the head, skip the body
        const start = lineOf(code.length - code.trimStart().length);
        const syms = statement(code + ';', docFor(start));
        last = { syms, line: lines[lines.length - 1] };
        skipBody = true; depth = 1; lead = null;
        code = ''; lines = []; comments = [];
        continue;
      }
      depth++;
    } else if (ch === '}' && paren === 0) {
      if (depth === 0) { reset(); continue; }        // the end of extern "C" { ... }
      depth--;
    }
    if (ch === ';' && depth === 0 && paren === 0) { push(ch); finish(); continue; }
    if (!code && /\s/.test(ch)) continue;
    push(ch);
  }
  return { symbols, includes };
}

/* ---------------- Python (.py and .pyi stubs) ---------------- */

export function scanPy(text) {
  const symbols = [];
  const L = text.split('\n');
  const indentOf = (l) => l.length - l.trimStart().length;
  // a docstring starting at line index k (after a def/class line)
  const docAt = (k) => {
    while (k < L.length && !L[k].trim()) k++;
    const m = /^\s*[rRuU]?("""|''')/.exec(L[k] || '');
    if (!m) return '';
    const q = m[1];
    let s = L[k].trim().slice(m[0].trim().length);
    if (s.includes(q)) return s.slice(0, s.indexOf(q)).trim();
    const out = [s];
    const ind = indentOf(L[k]);
    for (k++; k < L.length; k++) {
      const t = L[k];
      if (t.includes(q)) { out.push(t.slice(0, t.indexOf(q))); break; }
      out.push(t.slice(Math.min(ind, indentOf(t))));
    }
    return out.join('\n').replace(/^\n+|\s+$/g, '');
  };
  const moduleDoc = docAt(0);
  let cls = null, clsIndent = -1, bodyIndent = -1;
  for (let k = 0; k < L.length; k++) {
    const l = L[k];
    if (!l.trim() || /^\s*#/.test(l)) continue;
    const ind = indentOf(l);
    if (cls && ind <= clsIndent) cls = null;
    if (cls && bodyIndent < 0) bodyIndent = ind;          // the class body's indent
    let m = /^(\s*)class\s+([A-Za-z_]\w*)\s*(\([^)]*\))?\s*:/.exec(l);
    if (m) {
      if (ind === 0 || cls) { /* top level, or nested in a class (rare) */ }
      if (ind > 0 && !cls) continue;
      const s = { name: m[2], kind: 'class', owner: cls ? cls.name : null, sig: `class ${m[2]}${m[3] || ''}`, doc: docAt(k + 1), line: k + 1 };
      symbols.push(s);
      if (!cls) { cls = s; clsIndent = ind; bodyIndent = -1; }
      continue;
    }
    m = /^(\s*)(?:async\s+)?def\s+([A-Za-z_]\w*)\s*\(/.exec(l);
    if (m) {
      if (ind > 0 && !(cls && ind > clsIndent)) continue;      // nested functions: skip
      // the whole signature, it may span lines
      let sig = l.trim(), e = k;
      while (!/\)\s*(->\s*[^:]+)?:\s*(#.*)?$/.test(sig) && e + 1 < L.length && e - k < 12) sig += ' ' + L[++e].trim();
      sig = sig.replace(/:\s*(#.*)?$/, '').replace(/\s+/g, ' ').replace(/\(\s*self\s*,\s*/, '(').replace(/\(\s*self\s*\)/, '()');
      const method = cls && ind > clsIndent;
      symbols.push({ name: m[2], kind: method ? (m[2] === '__init__' ? 'constructor' : 'method') : 'function', owner: method ? cls.name : null,
        sig: !method ? sig.replace(/^def /, '') : m[2] === '__init__' ? sig.replace(/^def __init__/, cls.name).replace(/\s*->\s*None$/, '')
          : sig.replace(/^def /, `${cls.name}.`), doc: docAt(e + 1), line: k + 1 });
      continue;
    }
    // constants: NAME = 1  # doc     NAME: int = 1  # doc     NAME: int  # doc
    m = /^(\s*)([A-Za-z_]\w*)\s*(?::\s*([^=#]+?))?\s*(?:=\s*([^#]*?))?\s*(?:#\s?(.*))?$/.exec(l);
    if (m && (m[3] || m[4] !== undefined) && (ind === 0 || (cls && ind === bodyIndent))) {
      const owner = cls && ind === bodyIndent ? cls.name : null;
      if (ind > 0 && !owner) continue;
      const val = m[4] !== undefined && m[4] !== '...' ? ` = ${m[4]}` : '';
      symbols.push({ name: m[2], kind: 'const', owner, sig: `${owner ? owner + '.' : ''}${m[2]}${m[3] ? ': ' + m[3].trim() : ''}${val}`, doc: m[5] || '', line: k + 1 });
      continue;
    }
    // attributes set in methods: self.name = ...
    m = /^\s*self\.([A-Za-z]\w*)\s*(?::[^=]+)?=(?!=)/.exec(l);
    if (m && cls && ind > bodyIndent && !symbols.some((x) => x.owner === cls.name && x.name === m[1])) {
      symbols.push({ name: m[1], kind: 'const', owner: cls.name, sig: `${cls.name}.${m[1]}`, doc: '', line: k + 1 });
    }
  }
  return { symbols, doc: moduleDoc };
}
