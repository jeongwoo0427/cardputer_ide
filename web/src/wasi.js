// Minimal WASI (preview1) for running the xcc C compiler (cc.wasm) and the
// Python checker (pycheck.wasm, wasi-libc) in a browser worker. Files live in
// memory: a Map from absolute path to bytes. Only what those two import is here.

const E = { SUCCESS: 0, BADF: 8, EXIST: 20, INVAL: 28, ISDIR: 31, NOENT: 44, NOTDIR: 54, SPIPE: 70 };
const FILETYPE_DIR = 3, FILETYPE_FILE = 4;
const O_CREAT = 1, O_DIRECTORY = 2, O_EXCL = 4, O_TRUNC = 8;
const FDFLAG_APPEND = 1;

export class ExitError extends Error {
  constructor(code) { super(`exit ${code}`); this.code = code; }
}

export class MemFS {
  constructor() { this.files = new Map(); }
  norm(p) {
    const out = [];
    for (const s of p.split('/')) {
      if (!s || s === '.') continue;
      if (s === '..') out.pop(); else out.push(s);
    }
    return '/' + out.join('/');
  }
  isDir(p) {
    p = this.norm(p);
    if (p === '/') return true;
    const pre = p + '/';
    for (const k of this.files.keys()) if (k.startsWith(pre)) return true;
    return false;
  }
  read(p) { return this.files.get(this.norm(p)); }
  write(p, data) {
    this.files.set(this.norm(p), typeof data === 'string' ? new TextEncoder().encode(data) : data);
  }
  remove(p) { return this.files.delete(this.norm(p)); }
}

// Run a WASI command module. Returns { code, stdout, stderr }.
export async function runWasi(module, { args, fs }) {
  const enc = new TextEncoder(), dec = new TextDecoder();
  let mem = null;
  const u8 = () => new Uint8Array(mem.buffer);
  const dv = () => new DataView(mem.buffer);
  const str = (ptr, len) => dec.decode(u8().subarray(ptr, ptr + len));
  let stdout = '', stderr = '';

  // fd table: 0-2 stdio, 3 = preopened "/"
  const fds = new Map([[3, { dir: '/', isDir: true, preopen: true }]]);
  let nextFd = 4;
  const resolve = (dirfd, rel) => {
    const d = fds.get(dirfd);
    if (!d || !d.isDir) return null;
    return fs.norm(d.dir + '/' + rel);
  };
  const filestat = (buf, type, size) => {
    const v = dv();
    for (let i = 0; i < 64; i += 8) v.setBigUint64(buf + i, 0n, true);
    v.setUint8(buf + 16, type);
    v.setBigUint64(buf + 24, 1n, true);
    v.setBigUint64(buf + 32, BigInt(size), true);
  };

  const wasi = {
    args_sizes_get(argcPtr, sizePtr) {
      dv().setUint32(argcPtr, args.length, true);
      dv().setUint32(sizePtr, args.reduce((n, a) => n + enc.encode(a).length + 1, 0), true);
      return E.SUCCESS;
    },
    args_get(argvPtr, bufPtr) {
      let p = bufPtr;
      args.forEach((a, i) => {
        const b = enc.encode(a);
        dv().setUint32(argvPtr + i * 4, p, true);
        u8().set(b, p); u8()[p + b.length] = 0;
        p += b.length + 1;
      });
      return E.SUCCESS;
    },
    fd_prestat_get(fd, buf) {
      const f = fds.get(fd);
      if (!f || !f.preopen) return E.BADF;
      dv().setUint8(buf, 0);
      dv().setUint32(buf + 4, 1, true);   // name "/"
      return E.SUCCESS;
    },
    fd_prestat_dir_name(fd, ptr, len) {
      const f = fds.get(fd);
      if (!f || !f.preopen) return E.BADF;
      if (len > 0) u8()[ptr] = 0x2f;
      return E.SUCCESS;
    },
    path_open(dirfd, _dirflags, pathPtr, pathLen, oflags, _rb, _ri, fdflags, outPtr) {
      const p = resolve(dirfd, str(pathPtr, pathLen));
      if (!p) return E.BADF;
      const exists = fs.files.has(p);
      if (fs.isDir(p) && !exists) {
        if (oflags & O_CREAT) return E.ISDIR;
        const fd = nextFd++;
        fds.set(fd, { dir: p, isDir: true });
        dv().setUint32(outPtr, fd, true);
        return E.SUCCESS;
      }
      if (oflags & O_DIRECTORY) return E.NOTDIR;
      if (!exists) {
        if (!(oflags & O_CREAT)) return E.NOENT;
        fs.files.set(p, new Uint8Array(0));
      } else if ((oflags & O_CREAT) && (oflags & O_EXCL)) {
        return E.EXIST;
      }
      if (oflags & O_TRUNC) fs.files.set(p, new Uint8Array(0));
      const fd = nextFd++;
      fds.set(fd, { path: p, pos: 0, append: !!(fdflags & FDFLAG_APPEND) });
      dv().setUint32(outPtr, fd, true);
      return E.SUCCESS;
    },
    fd_close(fd) {
      if (!fds.has(fd) || fd === 3) return fd === 3 ? E.SUCCESS : E.BADF;
      fds.delete(fd);
      return E.SUCCESS;
    },
    fd_read(fd, iovs, iovsLen, nreadPtr) {
      const f = fds.get(fd);
      if (fd === 0) { dv().setUint32(nreadPtr, 0, true); return E.SUCCESS; }
      if (!f || f.isDir) return E.BADF;
      const data = fs.files.get(f.path) || new Uint8Array(0);
      let total = 0;
      for (let i = 0; i < iovsLen; i++) {
        const buf = dv().getUint32(iovs + i * 8, true), len = dv().getUint32(iovs + i * 8 + 4, true);
        const chunk = data.subarray(f.pos, f.pos + len);
        u8().set(chunk, buf);
        f.pos += chunk.length; total += chunk.length;
        if (chunk.length < len) break;
      }
      dv().setUint32(nreadPtr, total, true);
      return E.SUCCESS;
    },
    fd_write(fd, iovs, iovsLen, nwrittenPtr) {
      let total = 0;
      const parts = [];
      for (let i = 0; i < iovsLen; i++) {
        const buf = dv().getUint32(iovs + i * 8, true), len = dv().getUint32(iovs + i * 8 + 4, true);
        parts.push(u8().slice(buf, buf + len));
        total += len;
      }
      if (fd === 1 || fd === 2) {
        const s = parts.map((b) => dec.decode(b)).join('');
        if (fd === 1) stdout += s; else stderr += s;
      } else {
        const f = fds.get(fd);
        if (!f || f.isDir) return E.BADF;
        let data = fs.files.get(f.path) || new Uint8Array(0);
        if (f.append) f.pos = data.length;
        const end = f.pos + total;
        if (end > data.length) {
          const grown = new Uint8Array(Math.max(end, data.length * 2));
          grown.set(data);
          // keep logical length = max(old, end)
          data = grown.subarray(0, end);
        }
        for (const b of parts) { data.set(b, f.pos); f.pos += b.length; }
        fs.files.set(f.path, data);
      }
      dv().setUint32(nwrittenPtr, total, true);
      return E.SUCCESS;
    },
    fd_seek(fd, offset, whence, newPtr) {
      const f = fds.get(fd);
      if (!f || f.isDir) return fd <= 2 ? E.SPIPE : E.BADF;
      const size = (fs.files.get(f.path) || []).length;
      const off = Number(offset);
      const base = whence === 0 ? 0 : whence === 1 ? f.pos : size;
      if (base + off < 0) return E.INVAL;
      f.pos = base + off;
      dv().setBigUint64(newPtr, BigInt(f.pos), true);
      return E.SUCCESS;
    },
    fd_filestat_get(fd, buf) {
      const f = fds.get(fd);
      if (fd <= 2) { filestat(buf, 2, 0); return E.SUCCESS; }   // character device
      if (!f) return E.BADF;
      if (f.isDir) filestat(buf, FILETYPE_DIR, 0);
      else filestat(buf, FILETYPE_FILE, (fs.files.get(f.path) || []).length);
      return E.SUCCESS;
    },
    path_filestat_get(dirfd, _flags, pathPtr, pathLen, buf) {
      const p = resolve(dirfd, str(pathPtr, pathLen));
      if (!p) return E.BADF;
      if (fs.files.has(p)) { filestat(buf, FILETYPE_FILE, fs.files.get(p).length); return E.SUCCESS; }
      if (fs.isDir(p)) { filestat(buf, FILETYPE_DIR, 0); return E.SUCCESS; }
      return E.NOENT;
    },
    path_unlink_file(dirfd, pathPtr, pathLen) {
      const p = resolve(dirfd, str(pathPtr, pathLen));
      if (!p) return E.BADF;
      return fs.remove(p) ? E.SUCCESS : E.NOENT;
    },
    // fdstat: u8 filetype, u16 flags, u64 rights base, u64 rights inheriting
    fd_fdstat_get(fd, buf) {
      const f = fds.get(fd);
      if (fd > 2 && !f) return E.BADF;
      const v = dv();
      for (let i = 0; i < 24; i += 8) v.setBigUint64(buf + i, 0n, true);
      v.setUint8(buf, fd <= 2 ? 2 : f.isDir ? FILETYPE_DIR : FILETYPE_FILE);
      v.setBigUint64(buf + 8, 0xffffffffffffffffn, true);
      v.setBigUint64(buf + 16, 0xffffffffffffffffn, true);
      return E.SUCCESS;
    },
    fd_fdstat_set_flags(fd) { return fd <= 2 || fds.has(fd) ? E.SUCCESS : E.BADF; },
    random_get(buf, len) {
      crypto.getRandomValues(u8().subarray(buf, buf + len));
      return E.SUCCESS;
    },
    proc_exit(code) { throw new ExitError(code); },
  };

  // anything else a tool imports but never needs here (pycheck's file system code): "not supported"
  for (const imp of WebAssembly.Module.imports(module)) {
    if (imp.module === 'wasi_snapshot_preview1' && imp.kind === 'function' && !wasi[imp.name]) wasi[imp.name] = () => 52;   // ENOSYS
  }
  const inst = await WebAssembly.instantiate(module, { wasi_snapshot_preview1: wasi });
  mem = inst.exports.memory;
  let code = 0;
  try {
    inst.exports._start();
  } catch (e) {
    if (e instanceof ExitError) code = e.code;
    else { stderr += `\ncompiler crashed: ${e.message}\n`; code = 70; }
  }
  return { code, stdout, stderr };
}
