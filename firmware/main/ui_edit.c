/*
 * A small vim-style text editor for the Cardputer screen (hidden: opened from
 * Files, not from the home menu).
 *
 *   rows 1-9   text (30 columns, tabs shown as 4 spaces, long lines scroll sideways)
 *   row 10     mode / command line / messages
 *
 * Normal mode
 *   move     h j k l (arrows too)  w b e  0 ^ $  gg G  Ctrl+d/u half page  Ctrl+f/b page
 *   insert   i a I A o O
 *   change   x X dd D dw cw cc C J r~  p P  yy  u (undo)  Ctrl+r (redo)
 *   search   /text  n N        count prefix: 3j 5dd 2x ...
 *   command  :w  :q  :q!  :wq  :x  ZZ  :123 (go to line)  :set nu / nonu
 *   Ctrl+s saves in any mode.
 * Insert mode: type; Enter splits, Backspace joins, Tab inserts 4 spaces; Esc leaves.
 *
 * Files up to 32 KB are editable; bigger ones (or ones with NUL bytes) open read-only.
 */
#include <ctype.h>
#include <stdarg.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "ui_priv.h"

static const char *TAG = "edit";

#define ED_MAX       (32 * 1024)
#define TEXT_ROWS    9          /* screen rows 1..9 */
#define COLS         PF_UI_COLS
#define TABW         4
#define UNDO_DEPTH   12
#define UNDO_BYTES   (40 * 1024)

typedef struct {
    char *buf;                  /* whole text, lines joined with \n */
    size_t len;
    int cy, cx;
} snap_t;

typedef struct {
    char **ln;                  /* lines without the newline */
    int nl, cap;
    int cy, cx;                 /* cursor: line, byte in the line */
    int want_vx;                /* column wanted when moving up / down */
    int top, left;              /* first shown line, first shown column */
    bool dirty, ro, crlf, numbers;
    char path[200];
    char name[40];
    char msg[COLS + 1];
    uint16_t msg_color;
    char **yl;                  /* yanked lines (linewise) */
    int ynl;
    char *ys;                   /* yanked text inside a line (charwise) */
    snap_t undo[UNDO_DEPTH], redo[UNDO_DEPTH];
    int nundo, nredo;
    char search[40];
} ed_t;

static ed_t *E;

/* ---------- lines ---------- */

static char *dupn(const char *s, size_t n)
{
    char *p = malloc(n + 1);
    if (p) {
        memcpy(p, s, n);
        p[n] = '\0';
    }
    return p;
}

static bool grow(int need)
{
    if (need <= E->cap) {
        return true;
    }
    int cap = E->cap ? E->cap * 2 : 64;
    while (cap < need) {
        cap *= 2;
    }
    char **n = realloc(E->ln, cap * sizeof(char *));
    if (!n) {
        return false;
    }
    E->ln = n;
    E->cap = cap;
    return true;
}

static bool insert_line(int at, char *s)
{
    if (!s || !grow(E->nl + 1)) {
        free(s);
        return false;
    }
    memmove(&E->ln[at + 1], &E->ln[at], (E->nl - at) * sizeof(char *));
    E->ln[at] = s;
    E->nl++;
    return true;
}

static char *remove_line(int at)
{
    char *s = E->ln[at];
    memmove(&E->ln[at], &E->ln[at + 1], (E->nl - at - 1) * sizeof(char *));
    E->nl--;
    if (E->nl == 0) {
        E->ln[0] = dupn("", 0);
        E->nl = 1;
    }
    return s;
}

static void free_lines(void)
{
    for (int i = 0; i < E->nl; i++) {
        free(E->ln[i]);
    }
    E->nl = 0;
}

static size_t text_size(void)
{
    size_t n = 0;
    for (int i = 0; i < E->nl; i++) {
        n += strlen(E->ln[i]) + 1;
    }
    return n;
}

/* parse "a\nb\n..." into lines (replaces the buffer) */
static bool set_text(const char *t, size_t len)
{
    free_lines();
    size_t start = 0;
    for (size_t i = 0; i <= len; i++) {
        if (i == len || t[i] == '\n') {
            if (i == len && i == start && E->nl > 0) {
                break;                       /* text ended with a newline */
            }
            size_t e = i;
            if (e > start && t[e - 1] == '\r') {
                e--;
            }
            if (!grow(E->nl + 1)) {
                return false;
            }
            E->ln[E->nl] = dupn(t + start, e - start);
            if (!E->ln[E->nl]) {
                return false;
            }
            E->nl++;
            start = i + 1;
        }
    }
    if (E->nl == 0) {
        grow(1);
        E->ln[0] = dupn("", 0);
        E->nl = 1;
    }
    return true;
}

static char *join_text(size_t *len)
{
    size_t n = text_size();
    char *b = malloc(n ? n : 1);
    if (!b) {
        return NULL;
    }
    size_t o = 0;
    for (int i = 0; i < E->nl; i++) {
        size_t l = strlen(E->ln[i]);
        memcpy(b + o, E->ln[i], l);
        o += l;
        if (i < E->nl - 1) {
            b[o++] = '\n';
        }
    }
    *len = o;
    return b;
}

/* ---------- undo / redo (whole-text snapshots, small files) ---------- */

static size_t snaps_bytes(void)
{
    size_t n = 0;
    for (int i = 0; i < E->nundo; i++) {
        n += E->undo[i].len;
    }
    for (int i = 0; i < E->nredo; i++) {
        n += E->redo[i].len;
    }
    return n;
}

static void drop_oldest(snap_t *st, int *n)
{
    free(st[0].buf);
    memmove(&st[0], &st[1], (*n - 1) * sizeof(snap_t));
    (*n)--;
}

static bool take_snap(snap_t *s)
{
    s->buf = join_text(&s->len);
    s->cy = E->cy;
    s->cx = E->cx;
    return s->buf != NULL;
}

/* call before every change */
static void checkpoint(void)
{
    for (int i = 0; i < E->nredo; i++) {
        free(E->redo[i].buf);
    }
    E->nredo = 0;
    if (E->nundo == UNDO_DEPTH) {
        drop_oldest(E->undo, &E->nundo);
    }
    if (take_snap(&E->undo[E->nundo])) {
        E->nundo++;
    }
    while (E->nundo > 1 && snaps_bytes() > UNDO_BYTES) {
        drop_oldest(E->undo, &E->nundo);
    }
}

static void restore(snap_t *from, int *nfrom, snap_t *to, int *nto, const char *what)
{
    if (*nfrom == 0) {
        snprintf(E->msg, sizeof(E->msg), "Nothing to %s", what);
        return;
    }
    if (*nto == UNDO_DEPTH) {
        drop_oldest(to, nto);
    }
    if (take_snap(&to[*nto])) {
        (*nto)++;
    }
    snap_t *s = &from[*nfrom - 1];
    set_text(s->buf, s->len);
    E->cy = s->cy < E->nl ? s->cy : E->nl - 1;
    E->cx = s->cx;
    free(s->buf);
    (*nfrom)--;
    E->dirty = true;
}

/* ---------- columns (tabs) ---------- */

static int line_len(int y) { return (int)strlen(E->ln[y]); }

static int vcol(int y, int x)               /* byte -> screen column */
{
    int v = 0;
    const char *s = E->ln[y];
    for (int i = 0; i < x && s[i]; i++) {
        v = s[i] == '\t' ? (v / TABW + 1) * TABW : v + 1;
    }
    return v;
}

static int xfromv(int y, int want)          /* screen column -> byte */
{
    int v = 0, i = 0;
    const char *s = E->ln[y];
    while (s[i]) {
        int nv = s[i] == '\t' ? (v / TABW + 1) * TABW : v + 1;
        if (nv > want) {
            break;
        }
        v = nv;
        i++;
    }
    return i;
}

static int max_x(bool insert)
{
    int l = line_len(E->cy);
    return insert ? l : (l ? l - 1 : 0);
}

static void clamp(bool insert)
{
    if (E->cy < 0) {
        E->cy = 0;
    }
    if (E->cy >= E->nl) {
        E->cy = E->nl - 1;
    }
    int m = max_x(insert);
    if (E->cx > m) {
        E->cx = m;
    }
    if (E->cx < 0) {
        E->cx = 0;
    }
}

/* ---------- drawing ---------- */

static int gutter(void) { return E->numbers ? (E->nl >= 1000 ? 5 : 4) : 0; }

static void scroll_into_view(void)
{
    if (E->cy < E->top) {
        E->top = E->cy;
    } else if (E->cy >= E->top + TEXT_ROWS) {
        E->top = E->cy - TEXT_ROWS + 1;
    }
    int w = COLS - gutter();
    int v = vcol(E->cy, E->cx);
    if (v < E->left) {
        E->left = v;
    } else if (v >= E->left + w) {
        E->left = v - w + 1;
    }
}

static void draw_title(void)
{
    char t[PF_UI_COLS + 1];
    snprintf(t, sizeof(t), "%.14s%s%s", E->name, E->dirty ? " +" : "", E->ro ? " RO" : "");
    title(t);
}

static void draw_text(int mode)
{
    int g = gutter(), w = COLS - g;
    for (int r = 0; r < TEXT_ROWS; r++) {
        int y = E->top + r;
        char line[COLS + 1];
        int o = 0;
        if (y < E->nl) {
            if (g) {
                o = snprintf(line, sizeof(line), "%*d ", g - 1, y + 1);
            }
            /* expand tabs, cut to the shown columns */
            int v = 0;
            for (const char *s = E->ln[y]; *s && o < COLS; s++) {
                int n = *s == '\t' ? (v / TABW + 1) * TABW - v : 1;
                for (int k = 0; k < n && o < COLS; k++, v++) {
                    if (v >= E->left && v < E->left + w) {
                        unsigned char c = (unsigned char)*s;
                        line[o++] = *s == '\t' ? ' ' : (c < 0x20 || c > 0x7e) ? '.' : *s;
                    }
                }
            }
        } else {
            line[o++] = '~';
        }
        line[o] = '\0';
        pf_ui_line(ROW_FIRST + r, y < E->nl ? C_FG : C_DIM, C_BG, line);
        if (g && y < E->nl) {                     /* numbers dim */
            char num[8];
            snprintf(num, sizeof(num), "%*d", g - 1, y + 1);
            pf_ui_text_aa(0, (ROW_FIRST + r) * PF_UI_ROW_H, &pf_font_s, C_DIM, C_BG, num);
        }
    }
    /* cursor */
    int cr = E->cy - E->top;
    int cc = vcol(E->cy, E->cx) - E->left + g;
    if (cr >= 0 && cr < TEXT_ROWS && cc >= 0 && cc < COLS) {
        int px = cc * pf_font_s.w, py = (ROW_FIRST + cr) * PF_UI_ROW_H;
        if (mode == 1) {                          /* insert: bar */
            pf_ui_fill(px, py, 2, PF_UI_ROW_H, C_ACCENT);
        } else {
            char ch[2] = {' ', 0};
            const char *s = E->ln[E->cy];
            if (E->cx < (int)strlen(s) && (unsigned char)s[E->cx] >= 0x20 && (unsigned char)s[E->cx] <= 0x7e) {
                ch[0] = s[E->cx];
            }
            pf_ui_text_aa(px, py, &pf_font_s, C_BG, C_ACCENT, ch);
        }
    }
}

static void draw_bar(int mode, const char *cmd)
{
    char l[COLS + 1];
    uint16_t c = C_DIM;
    if (cmd) {
        snprintf(l, sizeof(l), "%s", cmd);
        c = PF_WHITE;
    } else if (E->msg[0]) {
        snprintf(l, sizeof(l), "%s", E->msg);
        c = E->msg_color;
    } else {
        char pos[16];
        snprintf(pos, sizeof(pos), "%d,%d", E->cy + 1, vcol(E->cy, E->cx) + 1);
        const char *m = mode == 1 ? "-- INSERT --" : E->ro ? "read-only" : "";
        snprintf(l, sizeof(l), "%-*s%s", COLS - (int)strlen(pos), m, pos);
        c = mode == 1 ? C_ACCENT : C_DIM;
    }
    pf_ui_line(ROW_HINT, c, C_BG, l);
    pf_ui_fill(0, PF_UI_ROWS * PF_UI_ROW_H, PF_UI_W, PF_UI_H - PF_UI_ROWS * PF_UI_ROW_H, C_BG);
}

static void say(uint16_t color, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void say(uint16_t color, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(E->msg, sizeof(E->msg), fmt, ap);
    va_end(ap);
    E->msg_color = color;
}

/* ---------- file ---------- */

static bool load(const char *path)
{
    struct stat st;
    size_t size = 0;
    if (stat(path, &st) == 0) {
        size = (size_t)st.st_size;
    }
    size_t want = size > ED_MAX ? ED_MAX : size;
    char *buf = malloc(want + 1);
    if (!buf) {
        return false;
    }
    size_t got = 0;
    FILE *f = fopen(path, "rb");
    if (f) {
        got = fread(buf, 1, want, f);
        fclose(f);
    } else if (errno != ENOENT) {
        free(buf);
        return false;
    }
    E->crlf = memchr(buf, '\r', got) != NULL;
    bool binary = memchr(buf, '\0', got) != NULL;
    if (binary) {
        for (size_t i = 0; i < got; i++) {
            if (!buf[i]) {
                buf[i] = '.';
            }
        }
    }
    bool ok = set_text(buf, got);
    free(buf);
    if (size > ED_MAX) {
        E->ro = true;
        say(C_WARN, "%luKB: first 32KB, read-only", (unsigned long)(size / 1024));
    } else if (binary) {
        E->ro = true;
        say(C_WARN, "Binary file: read-only");
    }
    return ok;
}

static bool save(void)
{
    if (E->ro) {
        say(C_ERR, "Read-only file");
        return false;
    }
    char tmp[210];
    snprintf(tmp, sizeof(tmp), "%s.tmp~", E->path);
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        say(C_ERR, "Can't write: %s", strerror(errno));
        return false;
    }
    bool ok = true;
    size_t total = 0;
    for (int i = 0; i < E->nl && ok; i++) {
        size_t l = strlen(E->ln[i]);
        ok = fwrite(E->ln[i], 1, l, f) == l;
        if (ok && (i < E->nl - 1 || l > 0)) {
            ok = fputs(E->crlf ? "\r\n" : "\n", f) >= 0;   /* files end with a newline */
            total += E->crlf ? 2 : 1;
        }
        total += l;
    }
    ok = fclose(f) == 0 && ok;
    if (ok) {
        unlink(E->path);
        ok = rename(tmp, E->path) == 0;
    }
    if (!ok) {
        unlink(tmp);
        say(C_ERR, "Save failed: %s", strerror(errno));
        return false;
    }
    E->dirty = false;
    say(C_OK, "Saved %d lines, %luB", E->nl, (unsigned long)total);
    ESP_LOGI(TAG, "saved %s (%lu bytes)", E->path, (unsigned long)total);
    return true;
}

/* ---------- motions ---------- */

static int cls(int c) { return c == ' ' || c == '\t' || !c ? 0 : (isalnum(c) || c == '_') ? 1 : 2; }

static void word_fwd(void)
{
    const char *s = E->ln[E->cy];
    int x = E->cx, l = (int)strlen(s);
    int c0 = x < l ? cls((unsigned char)s[x]) : 0;
    while (x < l && cls((unsigned char)s[x]) == c0 && c0) {
        x++;
    }
    while (x < l && cls((unsigned char)s[x]) == 0) {
        x++;
    }
    if (x >= l && E->cy < E->nl - 1) {
        E->cy++;
        s = E->ln[E->cy];
        x = 0;
        while (s[x] && cls((unsigned char)s[x]) == 0) {
            x++;
        }
    }
    E->cx = x;
}

static void word_back(void)
{
    int x = E->cx;
    if (x == 0 && E->cy > 0) {
        E->cy--;
        x = line_len(E->cy);
    }
    const char *s = E->ln[E->cy];
    while (x > 0 && cls((unsigned char)s[x - 1]) == 0) {
        x--;
    }
    if (x > 0) {
        int c = cls((unsigned char)s[x - 1]);
        while (x > 0 && cls((unsigned char)s[x - 1]) == c) {
            x--;
        }
    }
    E->cx = x;
}

static void word_end(void)
{
    const char *s = E->ln[E->cy];
    int l = (int)strlen(s), x = E->cx + 1;
    while (x < l && cls((unsigned char)s[x]) == 0) {
        x++;
    }
    if (x >= l) {
        if (E->cy < E->nl - 1) {
            E->cy++;
            E->cx = 0;
            word_end();
        }
        return;
    }
    int c = cls((unsigned char)s[x]);
    while (x + 1 < l && cls((unsigned char)s[x + 1]) == c) {
        x++;
    }
    E->cx = x;
}

static int first_nonblank(int y)
{
    const char *s = E->ln[y];
    int x = 0;
    while (s[x] == ' ' || s[x] == '\t') {
        x++;
    }
    return x;
}

static bool find(bool fwd)
{
    if (!E->search[0]) {
        say(C_WARN, "No search yet");
        return false;
    }
    for (int k = 1; k <= E->nl + 1; k++) {
        int y = fwd ? (E->cy + (k > 1 ? k - 1 : 0)) % E->nl : ((E->cy - (k > 1 ? k - 1 : 0)) % E->nl + E->nl) % E->nl;
        const char *s = E->ln[y];
        if (fwd) {
            const char *start = (k == 1) ? s + E->cx + 1 : s;
            if (k == 1 && E->cx >= (int)strlen(s)) {
                continue;
            }
            const char *p = strstr(start, E->search);
            if (p) {
                E->cy = y;
                E->cx = (int)(p - s);
                return true;
            }
        } else {
            int lim = k == 1 ? E->cx : (int)strlen(s) + 1;
            const char *best = NULL;
            for (const char *p = strstr(s, E->search); p && p - s < lim; p = strstr(p + 1, E->search)) {
                best = p;
            }
            if (best) {
                E->cy = y;
                E->cx = (int)(best - s);
                return true;
            }
        }
    }
    say(C_WARN, "Not found: %.18s", E->search);
    return false;
}

/* ---------- edits ---------- */

static void set_line(int y, char *s)
{
    if (s) {
        free(E->ln[y]);
        E->ln[y] = s;
        E->dirty = true;
    }
}

static void delete_chars(int y, int x, int n, bool yank)
{
    const char *s = E->ln[y];
    int l = (int)strlen(s);
    if (x >= l || n <= 0) {
        return;
    }
    if (x + n > l) {
        n = l - x;
    }
    if (yank) {
        free(E->ys);
        E->ys = dupn(s + x, n);
    }
    char *t = malloc(l - n + 1);
    if (!t) {
        return;
    }
    memcpy(t, s, x);
    memcpy(t + x, s + x + n, l - x - n + 1);
    set_line(y, t);
}

static bool insert_text(const char *txt)
{
    size_t add = strlen(txt);
    if (text_size() + add > ED_MAX) {
        say(C_ERR, "File would pass 32 KB");
        return false;
    }
    const char *s = E->ln[E->cy];
    size_t l = strlen(s);
    char *t = malloc(l + add + 1);
    if (!t) {
        return false;
    }
    memcpy(t, s, E->cx);
    memcpy(t + E->cx, txt, add);
    memcpy(t + E->cx + add, s + E->cx, l - E->cx + 1);
    set_line(E->cy, t);
    E->cx += (int)add;
    return true;
}

static void split_line(void)
{
    if (text_size() + 1 > ED_MAX) {
        say(C_ERR, "File would pass 32 KB");
        return;
    }
    const char *s = E->ln[E->cy];
    int ind = first_nonblank(E->cy);             /* keep the indent */
    if (ind > E->cx) {
        ind = E->cx;
    }
    size_t rest = strlen(s + E->cx);
    char *nl = malloc(ind + rest + 1);
    if (!nl) {
        return;
    }
    memcpy(nl, s, ind);
    memcpy(nl + ind, s + E->cx, rest + 1);
    char *head = dupn(s, E->cx);
    if (!head) {
        free(nl);
        return;
    }
    set_line(E->cy, head);
    if (insert_line(E->cy + 1, nl)) {
        E->cy++;
        E->cx = ind;
    }
}

static void join_lines(int y, bool space)
{
    if (y >= E->nl - 1) {
        return;
    }
    const char *a = E->ln[y], *b = E->ln[y + 1];
    while (space && (*b == ' ' || *b == '\t')) {
        b++;
    }
    size_t la = strlen(a), lb = strlen(b);
    bool sp = space && la && lb && a[la - 1] != ' ';
    char *t = malloc(la + lb + 2);
    if (!t) {
        return;
    }
    memcpy(t, a, la);
    if (sp) {
        t[la] = ' ';
    }
    memcpy(t + la + (sp ? 1 : 0), b, lb + 1);
    free(remove_line(y + 1));
    set_line(y, t);
    E->cx = (int)la;
}

static void yank_lines(int y, int n)
{
    for (int i = 0; i < E->ynl; i++) {
        free(E->yl[i]);
    }
    free(E->yl);
    E->ynl = 0;
    if (y + n > E->nl) {
        n = E->nl - y;
    }
    E->yl = malloc(n * sizeof(char *));
    if (!E->yl) {
        return;
    }
    for (int i = 0; i < n; i++) {
        E->yl[i] = dupn(E->ln[y + i], strlen(E->ln[y + i]));
    }
    E->ynl = n;
    free(E->ys);
    E->ys = NULL;
}

static void delete_lines(int y, int n)
{
    yank_lines(y, n);
    for (int i = 0; i < n && y < E->nl; i++) {
        bool last = E->nl == 1;
        free(remove_line(y));
        if (last) {
            break;
        }
    }
    E->cy = y < E->nl ? y : E->nl - 1;
    E->cx = first_nonblank(E->cy);
    E->dirty = true;
}

static void put(bool after)
{
    if (E->ys) {                                 /* charwise */
        if (after && line_len(E->cy)) {
            E->cx++;
        }
        insert_text(E->ys);
        E->cx--;
        return;
    }
    if (!E->ynl) {
        say(C_WARN, "Nothing yanked");
        return;
    }
    int at = after ? E->cy + 1 : E->cy;
    for (int i = 0; i < E->ynl; i++) {
        insert_line(at + i, dupn(E->yl[i], strlen(E->yl[i])));
    }
    E->cy = at;
    E->cx = first_nonblank(at);
    E->dirty = true;
}

/* ---------- command line ---------- */

/* read a line after ':' or '/'; false if cancelled */
static bool read_cmd(char lead, char *out, size_t n)
{
    size_t l = 0;
    out[0] = '\0';
    while (1) {
        char shown[COLS + 1];
        snprintf(shown, sizeof(shown), "%c%s_", lead, l > COLS - 3 ? out + l - (COLS - 3) : out);
        draw_bar(0, shown);
        pf_key_t k;
        if (!pf_kbd_get(&k, portMAX_DELAY)) {
            continue;
        }
        if (k.key == PF_KEY_ENTER) {
            return true;
        } else if (k.key == PF_KEY_ESC || k.key == PF_KEY_G0) {
            return false;
        } else if (k.key == PF_KEY_BACKSPACE || k.key == PF_KEY_DELETE) {
            if (!l) {
                return false;
            }
            out[--l] = '\0';
        } else if (k.key >= 0x20 && k.key <= 0x7e && l + 1 < n) {
            out[l++] = (char)k.key;
            out[l] = '\0';
        }
    }
}

/* returns true when the editor should close */
static bool ex_command(const char *c)
{
    while (*c == ' ') {
        c++;
    }
    if (!*c) {
        return false;
    }
    if (isdigit((unsigned char)*c)) {
        int n = atoi(c);
        E->cy = n < 1 ? 0 : n > E->nl ? E->nl - 1 : n - 1;
        E->cx = first_nonblank(E->cy);
        return false;
    }
    if (strcmp(c, "w") == 0) {
        save();
        return false;
    }
    if (strcmp(c, "wq") == 0 || strcmp(c, "x") == 0) {
        if (!E->dirty && strcmp(c, "x") == 0) {
            return true;
        }
        return save();
    }
    if (strcmp(c, "q") == 0) {
        if (E->dirty) {
            say(C_ERR, "Not saved (:q! to drop)");
            return false;
        }
        return true;
    }
    if (strcmp(c, "q!") == 0) {
        return true;
    }
    if (strcmp(c, "set nu") == 0 || strcmp(c, "set number") == 0) {
        E->numbers = true;
        return false;
    }
    if (strcmp(c, "set nonu") == 0 || strcmp(c, "set nonumber") == 0) {
        E->numbers = false;
        return false;
    }
    say(C_ERR, "Unknown: :%.24s", c);
    return false;
}

/* ---------- main loop ---------- */

static bool is_ctrl(const pf_key_t *k, char c)
{
    return (k->mods & PF_MOD_CTRL) && (k->key == c || k->key == c - 32);
}

static void insert_mode(void)
{
    say(0, "%s", "");
    E->msg[0] = '\0';
    while (1) {
        clamp(true);
        scroll_into_view();
        draw_title();
        draw_text(1);
        draw_bar(1, NULL);
        pf_key_t k;
        if (!pf_kbd_get(&k, portMAX_DELAY)) {
            continue;
        }
        E->msg[0] = '\0';
        if (k.key == PF_KEY_ESC || k.key == PF_KEY_G0) {
            if (E->cx > 0) {
                E->cx--;
            }
            return;
        } else if (is_ctrl(&k, 's')) {
            save();
        } else if (k.key == PF_KEY_ENTER) {
            split_line();
        } else if (k.key == PF_KEY_BACKSPACE) {
            if (E->cx > 0) {
                E->cx--;
                delete_chars(E->cy, E->cx, 1, false);
            } else if (E->cy > 0) {
                E->cy--;
                join_lines(E->cy, false);
            }
        } else if (k.key == PF_KEY_DELETE) {
            if (E->cx < line_len(E->cy)) {
                delete_chars(E->cy, E->cx, 1, false);
            } else {
                join_lines(E->cy, false);
            }
        } else if (k.key == PF_KEY_TAB) {
            insert_text("    ");
        } else if (k.key == PF_KEY_LEFT) {
            E->cx--;
        } else if (k.key == PF_KEY_RIGHT) {
            E->cx++;
        } else if (k.key == PF_KEY_UP && E->cy > 0) {
            E->cy--;
        } else if (k.key == PF_KEY_DOWN && E->cy < E->nl - 1) {
            E->cy++;
        } else if (k.key >= 0x20 && k.key <= 0x7e) {
            char c[2] = {(char)k.key, 0};
            insert_text(c);
        }
    }
}

static void enter_insert(void)
{
    if (E->ro) {
        say(C_ERR, "Read-only file");
        return;
    }
    insert_mode();
}

static void edit_loop(void)
{
    int count = 0;
    int pending = 0;                 /* d c y g Z r */
    while (1) {
        clamp(false);
        scroll_into_view();
        draw_title();
        draw_text(0);
        draw_bar(0, NULL);
        pf_key_t k;
        if (!pf_kbd_get(&k, portMAX_DELAY)) {
            continue;
        }
        int key = k.key;
        if (key != ':' && key != '/') {
            E->msg[0] = '\0';
        }
        if (is_ctrl(&k, 's')) {
            save();
            continue;
        }
        if (is_ctrl(&k, 'd') || is_ctrl(&k, 'u') || is_ctrl(&k, 'f') || is_ctrl(&k, 'b')) {
            int lc = (key | 0x20);
            int d = lc == 'd' ? TEXT_ROWS / 2 : lc == 'u' ? -TEXT_ROWS / 2 : lc == 'f' ? TEXT_ROWS : -TEXT_ROWS;
            E->cy += d;
            E->top += d;
            if (E->top < 0) {
                E->top = 0;
            }
            if (E->top > E->nl - 1) {
                E->top = E->nl - 1 > 0 ? E->nl - 1 : 0;
            }
            continue;
        }
        if (is_ctrl(&k, 'r')) {
            restore(E->redo, &E->nredo, E->undo, &E->nundo, "redo");
            continue;
        }
        if (pending == 'r') {
            pending = 0;
            if (key >= 0x20 && key <= 0x7e && !E->ro && E->cx < line_len(E->cy)) {
                checkpoint();
                char *t = dupn(E->ln[E->cy], strlen(E->ln[E->cy]));
                if (t) {
                    t[E->cx] = (char)key;
                    set_line(E->cy, t);
                }
            }
            continue;
        }
        if (key >= '1' && key <= '9' && !pending) {
            count = count * 10 + (key - '0');
            continue;
        }
        if (key == '0' && count && !pending) {
            count *= 10;
            continue;
        }
        int n = count ? count : 1;
        bool had_count = count != 0;
        count = 0;

        if (pending == 'g') {
            pending = 0;
            if (key == 'g') {
                E->cy = n > 1 ? n - 1 : 0;
                E->cx = first_nonblank(E->cy);
            }
            continue;
        }
        if (pending == 'Z') {
            pending = 0;
            if (key == 'Z' && (!E->dirty || save())) {
                return;
            }
            if (key == 'Q') {
                return;
            }
            continue;
        }
        if (pending == 'd' || pending == 'c' || pending == 'y') {
            int op = pending;
            pending = 0;
            if (E->ro && op != 'y') {
                say(C_ERR, "Read-only file");
                continue;
            }
            if (key == op) {                         /* dd cc yy */
                if (op == 'y') {
                    yank_lines(E->cy, n);
                    say(C_DIM, "%d line%s yanked", E->ynl, E->ynl == 1 ? "" : "s");
                } else if (op == 'd') {
                    checkpoint();
                    delete_lines(E->cy, n);
                } else {
                    checkpoint();
                    int ind = first_nonblank(E->cy);
                    yank_lines(E->cy, 1);
                    set_line(E->cy, dupn(E->ln[E->cy], ind));
                    E->cx = ind;
                    enter_insert();
                }
            } else if (key == 'w' || key == 'e' || key == '$') {
                int x0 = E->cx, y0 = E->cy;
                int x1;
                if (key == '$') {
                    x1 = line_len(E->cy);
                } else {
                    for (int i = 0; i < n; i++) {
                        key == 'w' && op != 'c' ? word_fwd() : word_end();
                    }
                    x1 = E->cy != y0 ? line_len(y0) : (key == 'w' && op != 'c' ? E->cx : E->cx + 1);
                    E->cy = y0;
                }
                E->cx = x0;
                if (op == 'y') {
                    free(E->ys);
                    E->ys = dupn(E->ln[y0] + x0, x1 - x0);
                    say(C_DIM, "Yanked");
                } else {
                    checkpoint();
                    delete_chars(y0, x0, x1 - x0, true);
                    if (op == 'c') {
                        enter_insert();
                    }
                }
            }
            continue;
        }

        switch (key) {
        case 'h': case PF_KEY_LEFT: E->cx -= n; break;
        case 'l': case PF_KEY_RIGHT: E->cx += n; break;
        case 'j': case PF_KEY_DOWN: case PF_KEY_ENTER:
            E->cy += n;
            E->cx = xfromv(E->cy < E->nl ? E->cy : E->nl - 1, E->want_vx);
            break;
        case 'k': case PF_KEY_UP:
            E->cy -= n;
            E->cx = xfromv(E->cy > 0 ? E->cy : 0, E->want_vx);
            break;
        case 'w': for (int i = 0; i < n; i++) word_fwd(); break;
        case 'b': for (int i = 0; i < n; i++) word_back(); break;
        case 'e': for (int i = 0; i < n; i++) word_end(); break;
        case '0': E->cx = 0; break;
        case '^': E->cx = first_nonblank(E->cy); break;
        case '$': E->cx = line_len(E->cy); break;
        case 'G': E->cy = had_count ? n - 1 : E->nl - 1; E->cx = first_nonblank(E->cy < E->nl ? E->cy : E->nl - 1); break;
        case 'g': case 'Z': case 'd': case 'c': case 'y': case 'r':
            pending = key;
            if (count == 0 && n > 1) {
                count = n;                           /* keep 3 in 3dd */
            }
            break;
        case 'i': checkpoint(); enter_insert(); break;
        case 'a': checkpoint(); if (line_len(E->cy)) E->cx++; enter_insert(); break;
        case 'I': checkpoint(); E->cx = first_nonblank(E->cy); enter_insert(); break;
        case 'A': checkpoint(); E->cx = line_len(E->cy); enter_insert(); break;
        case 'o':
        case 'O':
            if (E->ro) {
                say(C_ERR, "Read-only file");
                break;
            }
            checkpoint();
            {
                int ind = first_nonblank(E->cy);
                int at = key == 'o' ? E->cy + 1 : E->cy;
                if (insert_line(at, dupn(E->ln[E->cy], ind))) {
                    E->cy = at;
                    E->cx = ind;
                    E->dirty = true;
                    insert_mode();
                }
            }
            break;
        case 'x':
        case 'X':
            if (E->ro) {
                say(C_ERR, "Read-only file");
                break;
            }
            checkpoint();
            if (key == 'x') {
                delete_chars(E->cy, E->cx, n, true);
            } else if (E->cx > 0) {
                int m = n > E->cx ? E->cx : n;
                E->cx -= m;
                delete_chars(E->cy, E->cx, m, true);
            }
            break;
        case 'D':
        case 'C':
            if (E->ro) {
                say(C_ERR, "Read-only file");
                break;
            }
            checkpoint();
            delete_chars(E->cy, E->cx, line_len(E->cy) - E->cx, true);
            if (key == 'C') {
                enter_insert();
            }
            break;
        case 'J':
            if (!E->ro) {
                checkpoint();
                for (int i = 0; i < n; i++) {
                    join_lines(E->cy, true);
                }
            }
            break;
        case '~':
            if (!E->ro && E->cx < line_len(E->cy)) {
                checkpoint();
                char *t = dupn(E->ln[E->cy], strlen(E->ln[E->cy]));
                if (t) {
                    char c = t[E->cx];
                    t[E->cx] = isupper((unsigned char)c) ? tolower((unsigned char)c) : toupper((unsigned char)c);
                    set_line(E->cy, t);
                }
                E->cx++;
            }
            break;
        case 'p':
        case 'P':
            if (!E->ro) {
                checkpoint();
                put(key == 'p');
            }
            break;
        case 'u':
            restore(E->undo, &E->nundo, E->redo, &E->nredo, "undo");
            break;
        case 'n': find(true); break;
        case 'N': find(false); break;
        case '/': {
            char q[sizeof(E->search)];
            if (read_cmd('/', q, sizeof(q)) && q[0]) {
                strlcpy(E->search, q, sizeof(E->search));
                find(true);
            }
            break;
        }
        case ':': {
            char c[32];
            if (read_cmd(':', c, sizeof(c)) && ex_command(c)) {
                return;
            }
            break;
        }
        case PF_KEY_ESC:
        case PF_KEY_G0:
            if (!E->dirty) {
                return;
            }
            say(C_WARN, "Unsaved: :w saves, :q! drops");
            break;
        default:
            break;
        }
        if (key != 'j' && key != 'k' && key != PF_KEY_UP && key != PF_KEY_DOWN && key != PF_KEY_ENTER) {
            clamp(false);
            E->want_vx = vcol(E->cy, E->cx);
        }
    }
}

bool ui_edit_file(const char *path)
{
    E = calloc(1, sizeof(ed_t));
    if (!E) {
        return false;
    }
    strlcpy(E->path, path, sizeof(E->path));
    const char *b = strrchr(path, '/');
    strlcpy(E->name, b ? b + 1 : path, sizeof(E->name));
    E->msg_color = C_DIM;
    bool ok = load(path);
    if (!ok) {
        free_lines();
        free(E->ln);
        free(E);
        E = NULL;
        const char *l[] = {"Could not open the file", "", "Too big for the free memory,", "or the card can't be read"};
        message("Editor", l, 4, C_ERR);
        return false;
    }
    if (!E->msg[0]) {
        say(C_DIM, "%d lines  :w save  :q quit", E->nl);
    }
    clear_body();
    pf_kbd_flush();
    edit_loop();

    free_lines();
    free(E->ln);
    for (int i = 0; i < E->nundo; i++) {
        free(E->undo[i].buf);
    }
    for (int i = 0; i < E->nredo; i++) {
        free(E->redo[i].buf);
    }
    for (int i = 0; i < E->ynl; i++) {
        free(E->yl[i]);
    }
    free(E->yl);
    free(E->ys);
    free(E);
    E = NULL;
    return true;
}
