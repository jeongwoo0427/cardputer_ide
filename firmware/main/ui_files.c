/*
 * Files: browse the SD card.
 *   Enter   folder: open, app (in CardputerIDE/apps): run, text: editor
 *   Tab     actions (open in editor, rename, delete, copy, cut, paste, new, info)
 *   a-z 0-9 jump to the next name starting with that key
 *   < >     page up / down      Esc: up one folder (at the top: back)
 * System files (names starting with ".", the IDE's own folders) are drawn dim and
 * ask once more before they are changed.
 */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "pf_runner.h"
#include "ui_priv.h"

static const char *TAG = "files";

#define ROOT      "/sdcard"
#define APPS_DIR  "/sdcard/CardputerIDE/apps"
#define MAX_ENT   160
#define NAME_MAX_ 64

typedef struct {
    char name[NAME_MAX_];
    bool dir;
    bool sys;
    bool usb;                  /* the "USB drive" row at the top of Files */
    uint32_t size;
} ent_t;

static ent_t *s_ent;
static int s_n;
static char (*s_lab)[PF_UI_COLS + 2];
static const char **s_items;

/* clipboard: a path and whether Paste moves it */
static char s_clip[160];
static bool s_clip_move;

static const char *const SYS_NAMES[] = {
    "System Volume Information", "CardputerIDE/www", "CardputerIDE/ide", "cpx_platform.bin",
};

static bool is_system(const char *dir, const char *name)
{
    if (name[0] == '.') {
        return true;
    }
    char rel[200];
    const char *d = dir + strlen(ROOT);
    snprintf(rel, sizeof(rel), "%s%s%s", *d == '/' ? d + 1 : d, *d ? "/" : "", name);
    for (size_t i = 0; i < sizeof(SYS_NAMES) / sizeof(SYS_NAMES[0]); i++) {
        if (strcasecmp(rel, SYS_NAMES[i]) == 0) {
            return true;
        }
    }
    return false;
}

static int ent_cmp(const void *a, const void *b)
{
    const ent_t *x = a, *y = b;
    if (x->dir != y->dir) {
        return x->dir ? -1 : 1;
    }
    return strcasecmp(x->name, y->name);
}

static const char *ext_of(const char *name)
{
    const char *e = strrchr(name, '.');
    return e && e != name ? e + 1 : "";
}

static bool is_text_ext(const char *name)
{
    static const char *const T[] = {"c", "h", "cpp", "hpp", "py", "txt", "md", "json", "cfg", "ini", "csv", "log",
                                    "js", "ts", "html", "htm", "css", "toml", "yaml", "yml", "sh", "conf", "xml"};
    const char *e = ext_of(name);
    for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); i++) {
        if (strcasecmp(e, T[i]) == 0) {
            return true;
        }
    }
    return false;
}

static bool is_app_file(const char *dir, const char *name)
{
    const char *e = ext_of(name);
    return strcmp(dir, APPS_DIR) == 0 &&
           (strcasecmp(e, "wasm") == 0 || strcasecmp(e, "py") == 0 || strcasecmp(e, "elf") == 0);
}

static void fmt_size(char *out, size_t n, uint32_t b)
{
    if (b < 1024) {
        snprintf(out, n, "%luB", (unsigned long)b);
    } else if (b < 1024 * 1024) {
        snprintf(out, n, "%luK", (unsigned long)((b + 1023) / 1024));
    } else {
        snprintf(out, n, "%lu.%luM", (unsigned long)(b / 1048576), (unsigned long)(b % 1048576 * 10 / 1048576));
    }
}

static void join(char *out, size_t n, const char *dir, const char *name)
{
    snprintf(out, n, "%s/%s", dir, name);
}

/* Read the folder; entry 0 is ".." below the top. */
static void load_dir(const char *dir)
{
    s_n = 0;
    if (strcmp(dir, ROOT) != 0) {
        strlcpy(s_ent[0].name, "..", NAME_MAX_);
        s_ent[0].dir = true;
        s_ent[0].sys = false;
        s_ent[0].size = 0;
        s_ent[0].usb = false;
        s_n = 1;
    } else {
        /* the top of Files: the SD card as a USB drive on a computer */
        memset(&s_ent[0], 0, sizeof(ent_t));
        strlcpy(s_ent[0].name, "USB drive", NAME_MAX_);
        s_ent[0].usb = true;
        s_n = 1;
    }
    int first = s_n;
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL && s_n < MAX_ENT) {
            if (strlen(e->d_name) >= NAME_MAX_ || strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
                continue;
            }
            ent_t *t = &s_ent[s_n];
            strlcpy(t->name, e->d_name, NAME_MAX_);
            char p[200];
            join(p, sizeof(p), dir, e->d_name);
            struct stat st;
            t->dir = e->d_type == DT_DIR;
            t->size = 0;
            if (!t->dir && stat(p, &st) == 0) {
                t->size = (uint32_t)st.st_size;
            }
            t->sys = is_system(dir, e->d_name);
            t->usb = false;
            s_n++;
        }
        closedir(d);
    }
    qsort(s_ent + first, s_n - first, sizeof(ent_t), ent_cmp);
    for (int i = 0; i < s_n; i++) {
        char label[NAME_MAX_ + 2], v[12] = "";
        const ent_t *t = &s_ent[i];
        if (t->usb) {
            ui_row(s_lab[i], sizeof(s_lab[i]), ROW_GO, "USB drive", "SD on a computer");
            s_items[i] = s_lab[i];
            continue;
        }
        snprintf(label, sizeof(label), "%s%s", t->name, t->dir && strcmp(t->name, "..") ? "/" : "");
        if (!t->dir) {
            fmt_size(v, sizeof(v), t->size);
        }
        char row[PF_UI_COLS + 1];
        ui_row(row, sizeof(row), ROW_GO, label, v);
        snprintf(s_lab[i], sizeof(s_lab[i]), "%s%s", t->sys ? "\x03" : "", row);
        s_items[i] = s_lab[i];
    }
}

/* title: the folder's own name ("Files" at the top) */
static void title_for(char *out, size_t n, const char *dir)
{
    const char *rel = dir + strlen(ROOT);
    if (!*rel) {
        snprintf(out, n, "Files");
        return;
    }
    const char *b = strrchr(rel, '/');
    snprintf(out, n, "%.17s", b ? b + 1 : rel);
}

/* letters jump to the next entry that starts with them; Tab = actions */
#define RET_ACTIONS (-100)
static bool files_key(const pf_key_t *k, int *sel, int *ret)
{
    if (k->key == PF_KEY_TAB) {
        *ret = RET_ACTIONS;
        return true;
    }
    int c = k->key;
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') {
        for (int step = 1; step <= s_n; step++) {
            int i = (*sel + step) % s_n;
            int f = s_ent[i].name[0];
            if (f >= 'A' && f <= 'Z') {
                f += 'a' - 'A';
            }
            int want = c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
            if (f == want) {
                *sel = i;
                break;
            }
        }
    }
    return false;
}

/* recursive delete; false at the first error */
static bool rm_rf(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0) {
        return false;
    }
    if (!S_ISDIR(st.st_mode)) {
        return unlink(path) == 0;
    }
    DIR *d = opendir(path);
    if (!d) {
        return false;
    }
    struct dirent *e;
    bool ok = true;
    char *p = malloc(256);
    while (ok && p && (e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
            continue;
        }
        snprintf(p, 256, "%s/%s", path, e->d_name);
        ok = rm_rf(p);
    }
    free(p);
    closedir(d);
    return ok && rmdir(path) == 0;
}

static bool copy_file(const char *from, const char *to)
{
    FILE *in = fopen(from, "rb");
    if (!in) {
        return false;
    }
    FILE *out = fopen(to, "wb");
    if (!out) {
        fclose(in);
        return false;
    }
    char *buf = malloc(2048);
    bool ok = buf != NULL;
    size_t r;
    while (ok && (r = fread(buf, 1, 2048, in)) > 0) {
        ok = fwrite(buf, 1, r, out) == r;
    }
    free(buf);
    fclose(in);
    ok = fclose(out) == 0 && ok;
    if (!ok) {
        unlink(to);
    }
    return ok;
}

static bool copy_rec(const char *from, const char *to)
{
    struct stat st;
    if (stat(from, &st) != 0) {
        return false;
    }
    if (!S_ISDIR(st.st_mode)) {
        return copy_file(from, to);
    }
    if (mkdir(to, 0775) != 0 && errno != EEXIST) {
        return false;
    }
    DIR *d = opendir(from);
    if (!d) {
        return false;
    }
    struct dirent *e;
    bool ok = true;
    char *a = malloc(256), *b = malloc(256);
    ok = a && b;
    while (ok && (e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
            continue;
        }
        snprintf(a, 256, "%s/%s", from, e->d_name);
        snprintf(b, 256, "%s/%s", to, e->d_name);
        ok = copy_rec(a, b);
    }
    free(a);
    free(b);
    closedir(d);
    return ok;
}

static void error_msg(const char *what, const char *name)
{
    char l2[PF_UI_COLS + 1];
    snprintf(l2, sizeof(l2), "%.28s", name);
    const char *l[] = {what, l2, "", strerror(errno)};
    message("Files", l, 4, C_ERR);
}

/* a free name like "name copy.ext", "name copy 2.ext" */
static void free_name(char *out, size_t n, const char *dir, const char *name)
{
    char p[220];
    join(p, sizeof(p), dir, name);
    struct stat st;
    if (stat(p, &st) != 0) {
        strlcpy(out, name, n);
        return;
    }
    const char *dot = strrchr(name, '.');
    int base = dot && dot != name ? (int)(dot - name) : (int)strlen(name);
    for (int i = 1; i < 100; i++) {
        if (i == 1) {
            snprintf(out, n, "%.*s copy%s", base, name, name + base);
        } else {
            snprintf(out, n, "%.*s copy %d%s", base, name, i, name + base);
        }
        join(p, sizeof(p), dir, out);
        if (stat(p, &st) != 0) {
            return;
        }
    }
}

static bool valid_name(const char *n)
{
    if (!n[0] || strcmp(n, ".") == 0 || strcmp(n, "..") == 0) {
        return false;
    }
    for (const char *c = n; *c; c++) {
        if (strchr("/\\:*?\"<>|", *c)) {
            return false;
        }
    }
    return true;
}

static void open_entry(const char *dir, const ent_t *t);

/* Tab menu for the selected entry (t may be NULL in an empty folder) */
static void actions(const char *dir, const ent_t *t)
{
    char path[220] = "";
    if (t) {
        join(path, sizeof(path), dir, t->name);
    }
    enum { A_OPEN, A_EDIT, A_RENAME, A_DELETE, A_COPY, A_CUT, A_PASTE, A_NEWFILE, A_NEWDIR, A_INFO, A_USB };
    char r[11][PF_UI_COLS + 1];
    const char *items[11];
    int act[11], n = 0;
    bool real = t && !t->usb && strcmp(t->name, "..") != 0;
#define ADD(a, label, val) do { ui_row(r[n], sizeof(r[n]), ROW_GO, label, val); items[n] = r[n]; act[n++] = a; } while (0)
    if (real) {
        ADD(A_OPEN, t->dir ? "Open" : is_app_file(dir, t->name) ? "Run" : "Open", NULL);
        if (!t->dir) {
            ADD(A_EDIT, "Open in editor", NULL);
        }
        ADD(A_RENAME, "Rename", NULL);
        ADD(A_DELETE, "Delete", NULL);
        ADD(A_COPY, "Copy", NULL);
        ADD(A_CUT, "Cut (move)", NULL);
    }
    if (s_clip[0]) {
        const char *b = strrchr(s_clip, '/');
        char v[16];
        snprintf(v, sizeof(v), "%.13s", b ? b + 1 : s_clip);
        ADD(A_PASTE, s_clip_move ? "Move here" : "Paste here", v);
    }
    ADD(A_NEWFILE, "New file", NULL);
    ADD(A_NEWDIR, "New folder", NULL);
    if (real) {
        ADD(A_INFO, "Info", NULL);
    }
    ADD(A_USB, "USB drive", NULL);
#undef ADD
    int sel = 0;
    char ttl[PF_UI_COLS + 1];
    snprintf(ttl, sizeof(ttl), "%.17s", real ? t->name : "Files");
    int pick = list_menu(ttl, items, n, &sel, " Enter: select  Esc: back", NULL);
    if (pick < 0) {
        return;
    }
    char name[NAME_MAX_];
    switch (act[pick]) {
    case A_OPEN:
        open_entry(dir, t);
        break;
    case A_EDIT:
        ui_edit_file(path);
        break;
    case A_RENAME: {
        strlcpy(name, t->name, sizeof(name));
        if (!text_input("Rename", "New name", name, sizeof(name), false) || strcmp(name, t->name) == 0) {
            break;
        }
        if (!valid_name(name)) {
            const char *l[] = {"Not a valid name", "", "No / \\ : * ? \" < > |"};
            message("Rename", l, 3, C_ERR);
            break;
        }
        if (t->sys && !confirm("Rename", "This is a system file.", "Rename it anyway?")) {
            break;
        }
        char to[220];
        join(to, sizeof(to), dir, name);
        if (rename(path, to) != 0) {
            error_msg("Could not rename", t->name);
        }
        break;
    }
    case A_DELETE: {
        char q[PF_UI_COLS + 1];
        snprintf(q, sizeof(q), "Delete %.20s%s?", t->name, t->dir ? "/" : "");
        if (!confirm("Delete", q, t->dir ? "With everything in it." : "This can't be undone.")) {
            break;
        }
        if (t->sys && !confirm("Delete", "This is a system file.", "The IDE may need it. Sure?")) {
            break;
        }
        status(C_WARN, "Deleting...");
        if (!rm_rf(path)) {
            error_msg("Could not delete", t->name);
        }
        break;
    }
    case A_COPY:
    case A_CUT:
        strlcpy(s_clip, path, sizeof(s_clip));
        s_clip_move = act[pick] == A_CUT;
        break;
    case A_PASTE: {
        const char *b = strrchr(s_clip, '/');
        const char *src_name = b ? b + 1 : s_clip;
        char srcdir[160];
        snprintf(srcdir, sizeof(srcdir), "%.*s", (int)(b ? b - s_clip : 0), s_clip);
        if (s_clip_move && strcmp(srcdir, dir) == 0) {
            s_clip[0] = '\0';               /* moving into the same folder: nothing to do */
            break;
        }
        size_t cl = strlen(s_clip);
        if (strncmp(dir, s_clip, cl) == 0 && (dir[cl] == '/' || dir[cl] == '\0')) {
            const char *l[] = {"Can't put a folder", "inside itself"};
            message("Paste", l, 2, C_ERR);
            break;
        }
        free_name(name, sizeof(name), dir, src_name);
        char to[220];
        join(to, sizeof(to), dir, name);
        status(C_WARN, s_clip_move ? "Moving..." : "Copying...");
        bool ok = s_clip_move ? rename(s_clip, to) == 0 : copy_rec(s_clip, to);
        if (!ok) {
            error_msg(s_clip_move ? "Could not move" : "Could not copy", src_name);
        } else if (s_clip_move) {
            s_clip[0] = '\0';
        }
        break;
    }
    case A_NEWFILE:
    case A_NEWDIR: {
        name[0] = '\0';
        bool file = act[pick] == A_NEWFILE;
        if (!text_input(file ? "New file" : "New folder", "Name", name, sizeof(name), false) || !name[0]) {
            break;
        }
        if (!valid_name(name)) {
            const char *l[] = {"Not a valid name", "", "No / \\ : * ? \" < > |"};
            message(file ? "New file" : "New folder", l, 3, C_ERR);
            break;
        }
        char p[220];
        join(p, sizeof(p), dir, name);
        struct stat st;
        if (stat(p, &st) == 0) {
            const char *l[] = {"That name is taken"};
            message(file ? "New file" : "New folder", l, 1, C_ERR);
            break;
        }
        if (file) {
            FILE *f = fopen(p, "wb");
            if (!f) {
                error_msg("Could not create", name);
                break;
            }
            fclose(f);
            if (is_text_ext(name) || !strchr(name, '.')) {
                ui_edit_file(p);
            }
        } else if (mkdir(p, 0775) != 0) {
            error_msg("Could not create", name);
        }
        break;
    }
    case A_INFO: {
        struct stat st;
        char l0[PF_UI_COLS + 1], l1[PF_UI_COLS + 1], l2[PF_UI_COLS + 1], l3[PF_UI_COLS + 1], sz[16];
        snprintf(l0, sizeof(l0), "%.28s", t->name);
        const char *rel = dir + strlen(ROOT);
        snprintf(l1, sizeof(l1), "in %.25s", *rel ? rel : "/");
        if (stat(path, &st) == 0 && !t->dir) {
            fmt_size(sz, sizeof(sz), (uint32_t)st.st_size);
            snprintf(l2, sizeof(l2), "Size: %s (%lu bytes)", sz, (unsigned long)st.st_size);
        } else {
            snprintf(l2, sizeof(l2), "Folder");
        }
        snprintf(l3, sizeof(l3), "%s", t->sys ? "System file (used by the IDE)" : "");
        const char *l[] = {l0, l1, "", l2, l3};
        message("Info", l, 5, C_INFO);
        break;
    }
    case A_USB:
        usb_drive_screen();
        break;
    default:
        break;
    }
}

static void open_entry(const char *dir, const ent_t *t)
{
    char path[220];
    join(path, sizeof(path), dir, t->name);
    if (is_app_file(dir, t->name)) {
        char app[NAME_MAX_];
        snprintf(app, sizeof(app), "%.*s", (int)(strrchr(t->name, '.') - t->name), t->name);
        run_app(app);
    } else if (!strcasecmp(ext_of(t->name), "mp3") || !strcasecmp(ext_of(t->name), "wav")) {
        music_play_file(path);
    } else if (is_text_ext(t->name) || t->size < 64 * 1024) {
        ui_edit_file(path);
    } else {
        char sz[16], l1[PF_UI_COLS + 1];
        fmt_size(sz, sizeof(sz), t->size);
        snprintf(l1, sizeof(l1), "%.20s (%s)", t->name, sz);
        const char *l[] = {"No viewer for this file", l1, "", "Tab > Open in editor shows", "it as text"};
        message("Files", l, 5, C_WARN);
    }
}

void files_open(const char *start)
{
    if (!ui_ctx()->sd_ok) {
        const char *l[] = {"No SD card", "", "Insert a card and restart"};
        message("Files", l, 3, C_WARN);
        return;
    }
    s_ent = calloc(MAX_ENT, sizeof(ent_t));
    s_lab = calloc(MAX_ENT, sizeof(*s_lab));
    s_items = calloc(MAX_ENT, sizeof(char *));
    if (!s_ent || !s_lab || !s_items) {
        free(s_ent);
        free(s_lab);
        free(s_items);
        const char *l[] = {"Not enough memory"};
        message("Files", l, 1, C_ERR);
        return;
    }
    char dir[200];
    strlcpy(dir, start, sizeof(dir));
    int sel = 0;
    char back_to[NAME_MAX_] = "";
    while (1) {
        load_dir(dir);
        if (back_to[0]) {                        /* came up from a folder: select it */
            for (int i = 0; i < s_n; i++) {
                if (strcmp(s_ent[i].name, back_to) == 0) {
                    sel = i;
                }
            }
            back_to[0] = '\0';
        }
        char ttl[PF_UI_COLS + 1];
        title_for(ttl, sizeof(ttl), dir);
        static const char *const empty[] = {"\x02(empty folder)"};
        ui_list_key_hook(files_key);
        int pick = s_n ? list_menu(ttl, s_items, s_n, &sel, " Enter:open Tab:more Esc:up", NULL)
                       : list_menu(ttl, empty, 1, &sel, " Tab: more  Esc: up", NULL);
        if (pick == RET_ACTIONS) {
            actions(dir, s_n ? &s_ent[sel] : NULL);
            continue;
        }
        bool up = pick < 0 || (s_n && strcmp(s_ent[pick].name, "..") == 0);
        if (up) {
            if (strcmp(dir, ROOT) == 0) {
                break;
            }
            char *slash = strrchr(dir, '/');
            strlcpy(back_to, slash + 1, sizeof(back_to));
            *slash = '\0';
            sel = 0;
            continue;
        }
        if (!s_n) {
            continue;
        }
        ent_t *t = &s_ent[pick];
        if (t->usb) {
            usb_drive_screen();
            continue;
        }
        if (t->dir) {
            size_t l = strlen(dir);
            if (l + 1 + strlen(t->name) < sizeof(dir)) {
                snprintf(dir + l, sizeof(dir) - l, "/%s", t->name);
                sel = 0;
            }
            continue;
        }
        ent_t copy = *t;
        open_entry(dir, &copy);
    }
    free(s_ent);
    free(s_lab);
    free(s_items);
    s_ent = NULL;
    s_lab = NULL;
    s_items = NULL;
    ESP_LOGD(TAG, "closed");
}

void files_screen(void)
{
    files_open(ROOT);
}
