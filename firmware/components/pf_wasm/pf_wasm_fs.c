/*
 * WASI file access for WebAssembly apps: fopen / fread / fwrite / fseek / remove /
 * rename / mkdir / stat work on the SD card under /sdcard, as in ESP-IDF.
 *
 * The app sees one preopened directory, "/" (fd 3). xcc's libc resolves absolute
 * paths against it, so fopen("/sdcard/log.txt") arrives here as "sdcard/log.txt".
 * Only paths inside /sdcard are opened; anything else is ENOENT. Files an app
 * leaves open are closed when it ends (pf_wasm_fs_reset).
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "esp_log.h"
#include "pf_crumb.h"
#include "pf_wasm_priv.h"

#define CRUMB(name) pf_crumb_set("wasm:" name)
static const char *TAG = "pf_wasm_fs";

#define ROOT_FD   3          /* the preopened "/" */
#define FIRST_FD  4
#define MAX_FILES 8
#define PATH_MAX_ 256

/* WASI errno values */
enum {
    WE_OK = 0, WE_EACCES = 2, WE_EBADF = 8, WE_EEXIST = 20, WE_EINVAL = 28, WE_EIO = 29,
    WE_EISDIR = 31, WE_EMFILE = 33, WE_ENAMETOOLONG = 37, WE_ENOENT = 44, WE_ENOSPC = 51,
    WE_ENOSYS = 52, WE_ENOTDIR = 54, WE_ENOTEMPTY = 55, WE_ENOTCAPABLE = 76,
};

static int s_files[MAX_FILES];       /* host fds; -1 = free */
static bool s_init;

static int werr(int e)
{
    switch (e) {
    case ENOENT: return WE_ENOENT;
    case EEXIST: return WE_EEXIST;
    case EACCES: case EPERM: return WE_EACCES;
    case EISDIR: return WE_EISDIR;
    case ENOTDIR: return WE_ENOTDIR;
    case ENOTEMPTY: return WE_ENOTEMPTY;
    case ENOSPC: return WE_ENOSPC;
    case EMFILE: case ENFILE: return WE_EMFILE;
    case ENAMETOOLONG: return WE_ENAMETOOLONG;
    case EINVAL: return WE_EINVAL;
    case EBADF: return WE_EBADF;
    default: return WE_EIO;
    }
}

static void init_once(void)
{
    if (!s_init) {
        for (int i = 0; i < MAX_FILES; i++) {
            s_files[i] = -1;
        }
        s_init = true;
    }
}

/* wasm fd -> host fd, or -1 */
static int host_fd(int32_t fd)
{
    init_once();
    int i = fd - FIRST_FD;
    return i >= 0 && i < MAX_FILES ? s_files[i] : -1;
}

bool pf_wasm_fs_is_file(int32_t fd)
{
    return host_fd(fd) >= 0;
}

void pf_wasm_fs_reset(void)
{
    init_once();
    for (int i = 0; i < MAX_FILES; i++) {
        if (s_files[i] >= 0) {
            close(s_files[i]);
            s_files[i] = -1;
        }
    }
}

/* "sdcard/a/../b.txt" relative to fd 3 -> "/sdcard/b.txt"; only inside /sdcard */
static int resolve(wasm_exec_env_t env, int32_t dirfd, uint32_t path_off, uint32_t len, char *out)
{
    if (dirfd != ROOT_FD) {
        return WE_EBADF;
    }
    if (len >= PATH_MAX_ - 2) {
        return WE_ENAMETOOLONG;
    }
    const char *p = pf_wasm_app_ptr(env, path_off, len);
    if (!p) {
        return WE_EINVAL;
    }
    char in[PATH_MAX_];
    memcpy(in, p, len);
    in[len] = '\0';
    /* normalise: drop "." and empty parts, ".." goes up but never above "/" */
    size_t o = 0;
    out[0] = '\0';
    char *save = NULL;
    for (char *part = strtok_r(in, "/", &save); part; part = strtok_r(NULL, "/", &save)) {
        if (strcmp(part, ".") == 0) {
            continue;
        }
        if (strcmp(part, "..") == 0) {
            while (o > 0 && out[o - 1] != '/') {
                o--;
            }
            if (o > 0) {
                o--;
            }
            out[o] = '\0';
            continue;
        }
        size_t l = strlen(part);
        if (o + 1 + l >= PATH_MAX_) {
            return WE_ENAMETOOLONG;
        }
        out[o++] = '/';
        memcpy(out + o, part, l);
        o += l;
        out[o] = '\0';
    }
    if (strcmp(out, "/sdcard") != 0 && strncmp(out, "/sdcard/", 8) != 0) {
        return WE_ENOENT;                  /* only the SD card */
    }
    return WE_OK;
}

/* ---------- fd_* for files (pf_wasm.c sends fds >= 4 here) ---------- */

int32_t pf_wasm_fs_read(wasm_exec_env_t env, int32_t fd, uint32_t iovs, uint32_t n, uint32_t *nread)
{
    int h = host_fd(fd);
    const uint32_t *iov = pf_wasm_app_ptr(env, iovs, n * 8);
    if (h < 0) {
        return WE_EBADF;
    }
    if (!iov) {
        return WE_EINVAL;
    }
    uint32_t total = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t len = iov[i * 2 + 1];
        char *buf = pf_wasm_app_ptr(env, iov[i * 2], len);
        if (!buf) {
            return WE_EINVAL;
        }
        ssize_t r = read(h, buf, len);
        if (r < 0) {
            return werr(errno);
        }
        total += (uint32_t)r;
        if ((uint32_t)r < len) {
            break;                        /* end of file */
        }
    }
    *nread = total;
    return WE_OK;
}

int32_t pf_wasm_fs_write(wasm_exec_env_t env, int32_t fd, uint32_t iovs, uint32_t n, uint32_t *nwritten)
{
    int h = host_fd(fd);
    const uint32_t *iov = pf_wasm_app_ptr(env, iovs, n * 8);
    if (h < 0) {
        return WE_EBADF;
    }
    if (!iov) {
        return WE_EINVAL;
    }
    uint32_t total = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t len = iov[i * 2 + 1];
        const char *buf = pf_wasm_app_ptr(env, iov[i * 2], len);
        if (!buf) {
            return WE_EINVAL;
        }
        ssize_t r = write(h, buf, len);
        if (r < 0) {
            return werr(errno);
        }
        total += (uint32_t)r;
        if ((uint32_t)r < len) {
            break;                        /* card full */
        }
    }
    *nwritten = total;
    return WE_OK;
}

/* xcc's lseek passes a 32-bit size_t for the new offset: write 4 bytes, not WASI's 8 */
int32_t pf_wasm_fs_seek(wasm_exec_env_t env, int32_t fd, int64_t off, int32_t whence, uint32_t newoff_off)
{
    int h = host_fd(fd);
    if (h < 0) {
        return WE_EBADF;
    }
    uint32_t *newoff = pf_wasm_app_ptr(env, newoff_off, 4);
    if (!newoff || whence < 0 || whence > 2) {
        return WE_EINVAL;
    }
    off_t r = lseek(h, (off_t)off, whence);   /* WASI SET/CUR/END = 0/1/2, as POSIX */
    if (r < 0) {
        return werr(errno);
    }
    *newoff = (uint32_t)r;
    return WE_OK;
}

int32_t pf_wasm_fs_close(int32_t fd)
{
    int h = host_fd(fd);
    if (h < 0) {
        return WE_EBADF;
    }
    close(h);
    s_files[fd - FIRST_FD] = -1;
    return WE_OK;
}

/* filestat: 0 dev u64, 8 ino u64, 16 filetype u8, 24 nlink, 32 size, 40/48/56 times (ns) */
static void put_stat(uint8_t *buf, const struct stat *st)
{
    memset(buf, 0, 64);
    buf[16] = S_ISDIR(st->st_mode) ? 3 : 4;      /* directory / regular file */
    uint64_t one = 1, size = (uint64_t)st->st_size, ns = (uint64_t)st->st_mtime * 1000000000ULL;
    memcpy(buf + 24, &one, 8);
    memcpy(buf + 32, &size, 8);
    memcpy(buf + 40, &ns, 8);
    memcpy(buf + 48, &ns, 8);
    memcpy(buf + 56, &ns, 8);
}

int32_t pf_wasm_fs_filestat(wasm_exec_env_t env, int32_t fd, uint8_t *buf)
{
    int h = host_fd(fd);
    if (h < 0) {
        return WE_EBADF;
    }
    struct stat st;
    if (fstat(h, &st) != 0) {
        return werr(errno);
    }
    put_stat(buf, &st);
    return WE_OK;
}

/* ---------- preopen and path_* ---------- */

int32_t pf_wasm_fs_prestat_get(wasm_exec_env_t env, int32_t fd, uint32_t buf_off)
{
    if (fd != ROOT_FD) {
        return WE_EBADF;
    }
    uint8_t *buf = pf_wasm_app_ptr(env, buf_off, 8);
    if (!buf) {
        return WE_EINVAL;
    }
    uint32_t len = 1;                     /* "/" */
    memset(buf, 0, 8);                    /* tag 0: a directory */
    memcpy(buf + 4, &len, 4);
    return WE_OK;
}

static int32_t w_fd_prestat_dir_name(wasm_exec_env_t env, int32_t fd, uint32_t out_off, uint32_t size)
{
    CRUMB("wasi_fd_prestat_dir_name");
    if (fd != ROOT_FD) {
        return WE_EBADF;
    }
    char *out = pf_wasm_app_ptr(env, out_off, size);
    if (!out || size < 1) {
        return WE_EINVAL;
    }
    out[0] = '/';
    return WE_OK;
}

#define OFLAGS_CREAT     1
#define OFLAGS_DIRECTORY 2
#define OFLAGS_EXCL      4
#define OFLAGS_TRUNC     8
#define FDFLAGS_APPEND   1
#define RIGHT_FD_READ    (1ULL << 1)
#define RIGHT_FD_WRITE   (1ULL << 6)

static int32_t w_path_open(wasm_exec_env_t env, int32_t dirfd, int32_t dirflags, uint32_t path, uint32_t len,
                           int32_t oflags, int64_t rights, int64_t rights_inh, int32_t fdflags, uint32_t fd_off)
{
    CRUMB("wasi_path_open");
    init_once();
    char host[PATH_MAX_];
    int32_t e = resolve(env, dirfd, path, len, host);
    uint32_t *fd_out = pf_wasm_app_ptr(env, fd_off, 4);
    if (e != WE_OK) {
        return e;
    }
    if (!fd_out) {
        return WE_EINVAL;
    }
    struct stat st;
    bool exists = stat(host, &st) == 0;
    if (exists && S_ISDIR(st.st_mode)) {
        return WE_EISDIR;                  /* directories can't be read as files */
    }
    if (oflags & OFLAGS_DIRECTORY) {
        return exists ? WE_ENOTDIR : WE_ENOENT;
    }
    int slot = -1;
    for (int i = 0; i < MAX_FILES; i++) {
        if (s_files[i] < 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        return WE_EMFILE;
    }
    bool rd = rights & RIGHT_FD_READ, wr = rights & RIGHT_FD_WRITE;
    int flags = rd && wr ? O_RDWR : wr ? O_WRONLY : O_RDONLY;
    if (oflags & OFLAGS_CREAT) {
        flags |= O_CREAT;
    }
    if (oflags & OFLAGS_EXCL) {
        flags |= O_EXCL;
    }
    if (oflags & OFLAGS_TRUNC) {
        flags |= O_TRUNC;
    }
    if (fdflags & FDFLAGS_APPEND) {
        flags |= O_APPEND;
    }
    int h = open(host, flags, 0666);
    if (h < 0) {
        ESP_LOGD(TAG, "open %s: %d", host, errno);
        return werr(errno);
    }
    s_files[slot] = h;
    *fd_out = FIRST_FD + slot;
    return WE_OK;
}

static int32_t w_path_filestat_get(wasm_exec_env_t env, int32_t dirfd, int32_t flags, uint32_t path,
                                   uint32_t len, uint32_t buf_off)
{
    CRUMB("wasi_path_filestat_get");
    char host[PATH_MAX_];
    int32_t e = resolve(env, dirfd, path, len, host);
    uint8_t *buf = pf_wasm_app_ptr(env, buf_off, 64);
    if (e != WE_OK) {
        return e;
    }
    if (!buf) {
        return WE_EINVAL;
    }
    struct stat st;
    if (stat(host, &st) != 0) {
        if (strcmp(host, "/sdcard") == 0) {   /* FATFS can't stat its mount point */
            memset(&st, 0, sizeof(st));
            st.st_mode = S_IFDIR;
        } else {
            return werr(errno);
        }
    }
    put_stat(buf, &st);
    return WE_OK;
}

static int32_t w_path_create_directory(wasm_exec_env_t env, int32_t dirfd, uint32_t path, uint32_t len)
{
    CRUMB("wasi_path_create_directory");
    char host[PATH_MAX_];
    int32_t e = resolve(env, dirfd, path, len, host);
    if (e != WE_OK) {
        return e;
    }
    return mkdir(host, 0777) == 0 ? WE_OK : werr(errno);
}

static int32_t w_path_remove_directory(wasm_exec_env_t env, int32_t dirfd, uint32_t path, uint32_t len)
{
    CRUMB("wasi_path_remove_directory");
    char host[PATH_MAX_];
    int32_t e = resolve(env, dirfd, path, len, host);
    if (e != WE_OK) {
        return e;
    }
    if (strcmp(host, "/sdcard") == 0) {
        return WE_EACCES;
    }
    return rmdir(host) == 0 ? WE_OK : werr(errno);
}

static int32_t w_path_unlink_file(wasm_exec_env_t env, int32_t dirfd, uint32_t path, uint32_t len)
{
    CRUMB("wasi_path_unlink_file");
    char host[PATH_MAX_];
    int32_t e = resolve(env, dirfd, path, len, host);
    if (e != WE_OK) {
        return e;
    }
    struct stat st;
    if (stat(host, &st) == 0 && S_ISDIR(st.st_mode)) {
        return WE_EISDIR;
    }
    return unlink(host) == 0 ? WE_OK : werr(errno);
}

static int32_t w_path_rename(wasm_exec_env_t env, int32_t oldfd, uint32_t oldp, uint32_t oldlen,
                             int32_t newfd, uint32_t newp, uint32_t newlen)
{
    CRUMB("wasi_path_rename");
    char a[PATH_MAX_], b[PATH_MAX_];
    int32_t e = resolve(env, oldfd, oldp, oldlen, a);
    if (e == WE_OK) {
        e = resolve(env, newfd, newp, newlen, b);
    }
    if (e != WE_OK) {
        return e;
    }
    struct stat st;
    if (stat(b, &st) == 0 && !S_ISDIR(st.st_mode)) {
        unlink(b);                        /* POSIX rename replaces; FATFS doesn't */
    }
    return rename(a, b) == 0 ? WE_OK : werr(errno);
}

static NativeSymbol s_fs_symbols[] = {
    {"fd_prestat_dir_name",   w_fd_prestat_dir_name,   "(iii)i",       NULL},
    {"path_open",             w_path_open,             "(iiiiiIIii)i", NULL},
    {"path_filestat_get",     w_path_filestat_get,     "(iiiii)i",     NULL},
    {"path_create_directory", w_path_create_directory, "(iii)i",       NULL},
    {"path_remove_directory", w_path_remove_directory, "(iii)i",       NULL},
    {"path_unlink_file",      w_path_unlink_file,      "(iii)i",       NULL},
    {"path_rename",           w_path_rename,           "(iiiiii)i",    NULL},
};

void pf_wasm_fs_register(void)
{
    init_once();
    wasm_runtime_register_natives("wasi_snapshot_preview1", s_fs_symbols,
                                  sizeof(s_fs_symbols) / sizeof(s_fs_symbols[0]));
}
