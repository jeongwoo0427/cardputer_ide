// Python "build": main.py + the local modules it imports -> one bundle file.
// The firmware (pf_python.c) splits it again, so "import util" works and
// tracebacks name util.py with its own line numbers.
//
//   #@cide-bundle 1
//   #@cide-module main.py
//   ...
//   #@cide-module util.py
//   ...

const IMPORT_RE = /^[ \t]*(?:import[ \t]+([^\n#]+)|from[ \t]+([\w.]+)[ \t]+import\b)/gm;

export function importedModules(src) {
  const out = new Set();
  let m;
  IMPORT_RE.lastIndex = 0;
  while ((m = IMPORT_RE.exec(src))) {
    if (m[1]) {
      for (const part of m[1].split(',')) {
        const name = part.trim().split(/\s+/)[0].split('.')[0];
        if (name) out.add(name);
      }
    } else if (m[2] && !m[2].startsWith('.')) {
      out.add(m[2].split('.')[0]);
    }
  }
  return [...out];
}

// files: { 'main.py': text, 'util.py': text, ... } -> { text, modules: [...] }
// libs: Map name -> text of the IDE's Python libraries (servo, sht3x, ...); one the app
// imports (and has no file of its own for) goes into the bundle too.
export function bundlePython(files, entry = 'main.py', libs = new Map()) {
  if (!(entry in files)) throw new Error(`${entry} not found in the app`);
  const order = [];
  const seen = new Set();
  const visit = (name) => {
    if (seen.has(name)) return;
    seen.add(name);
    order.push(name);
    for (const mod of importedModules(files[name] ?? libs.get(name.slice(0, -3)))) {
      if (`${mod}.py` in files || libs.has(mod)) visit(`${mod}.py`);
    }
  };
  visit(entry);
  const parts = ['#@cide-bundle 1\n'];
  for (const name of order) {
    const src = files[name] ?? libs.get(name.slice(0, -3));
    parts.push(`#@cide-module ${name}\n`, src.endsWith('\n') ? src : src + '\n');
  }
  return { text: parts.join(''), modules: order };
}
