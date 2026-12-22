/* Expression evaluation for the Calculator: see calc_expr.h */
#include "calc_expr.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct {
    const char *s, *p;
    calc_ctx_t *c;
    const char *err;
    const char *at;
    int depth;
} P;

static void fail(P *p, const char *msg)
{
    if (!p->err) {
        p->err = msg;
        p->at = p->p;
    }
}

static void ws(P *p)
{
    while (*p->p == ' ' || *p->p == '\t') {
        p->p++;
    }
}

static bool accept(P *p, char ch)
{
    ws(p);
    if (*p->p == ch) {
        p->p++;
        return true;
    }
    return false;
}

static bool ident_start(char ch)
{
    return isalpha((unsigned char)ch) || ch == '_';
}

static int ident(P *p, char *out, int n)
{
    ws(p);
    int k = 0;
    if (!ident_start(*p->p)) {
        return 0;
    }
    while (isalnum((unsigned char)*p->p) || *p->p == '_') {
        if (k < n - 1) {
            out[k++] = *p->p;
        }
        p->p++;
    }
    out[k] = 0;
    return k;
}

static double *var_ref(calc_ctx_t *c, const char *name, bool create)
{
    for (int i = 0; i < c->nvars; i++) {
        if (strcmp(c->var[i].name, name) == 0) {
            return &c->var[i].v;
        }
    }
    if (!create) {
        return NULL;
    }
    if (c->nvars == CALC_VARS) {
        memmove(&c->var[0], &c->var[1], sizeof(c->var[0]) * (CALC_VARS - 1));   /* drop the oldest */
        c->nvars--;
    }
    snprintf(c->var[c->nvars].name, CALC_NAME_LEN, "%s", name);
    c->var[c->nvars].v = 0;
    return &c->var[c->nvars++].v;
}

/* 0x / 0b / 0o prefixed integer; false if not one */
static bool radix_num(P *p, uint64_t *out)
{
    const char *q = p->p;
    if (q[0] != '0' || !q[1] || !strchr("xXbBoO", q[1])) {
        return false;
    }
    int base = (q[1] == 'x' || q[1] == 'X') ? 16 : (q[1] == 'b' || q[1] == 'B') ? 2 : 8;
    q += 2;
    uint64_t v = 0;
    int digits = 0;
    for (;; q++) {
        if (*q == '_' || *q == '\'') {
            continue;                   /* 0b1010_1010 */
        }
        int d = isdigit((unsigned char)*q) ? *q - '0' : isxdigit((unsigned char)*q) ? tolower((unsigned char)*q) - 'a' + 10 : 99;
        if (d >= base) {
            break;
        }
        v = v * base + d;
        digits++;
    }
    if (!digits) {
        return false;
    }
    p->p = q;
    *out = v;
    return true;
}

/* ================= real mode ================= */

static double r_expr(P *p);

static double si_suffix(P *p, double v)
{
    static const struct { char c; double m; } SI[] = {
        {'p', 1e-12}, {'n', 1e-9}, {'u', 1e-6}, {'m', 1e-3}, {'k', 1e3}, {'K', 1e3}, {'M', 1e6}, {'G', 1e9}, {'T', 1e12},
    };
    char ch = *p->p;
    if (!ch || isalnum((unsigned char)p->p[1]) || p->p[1] == '_') {
        return v;                       /* "2max(..)", "3pi": not a suffix */
    }
    for (size_t i = 0; i < sizeof(SI) / sizeof(SI[0]); i++) {
        if (SI[i].c == ch) {
            p->p++;
            return v * SI[i].m;
        }
    }
    return v;
}

static double ang_in(P *p, double v) { return p->c->deg ? v * M_PI / 180.0 : v; }
static double ang_out(P *p, double v) { return p->c->deg ? v * 180.0 / M_PI : v; }

static int r_args(P *p, double *a, int max)
{
    int n = 0;
    if (!accept(p, '(')) {
        fail(p, "( expected");
        return 0;
    }
    if (accept(p, ')')) {
        return 0;
    }
    do {
        double v = r_expr(p);
        if (n < max) {
            a[n] = v;
        }
        n++;
    } while (accept(p, ','));
    if (!accept(p, ')')) {
        fail(p, ") expected");
    }
    return n;
}

static double r_call(P *p, const char *f)
{
    double a[2] = {0, 0};
    const char *at = p->p;
    int n = r_args(p, a, 2);
    if (p->err) {
        return 0;
    }
    struct { const char *name; int args; } const KNOWN[] = {
        {"sin", 1}, {"cos", 1}, {"tan", 1}, {"asin", 1}, {"acos", 1}, {"atan", 1}, {"atan2", 2},
        {"sinh", 1}, {"cosh", 1}, {"tanh", 1}, {"sqrt", 1}, {"cbrt", 1}, {"abs", 1}, {"ln", 1},
        {"log", 1}, {"log2", 1}, {"exp", 1}, {"floor", 1}, {"ceil", 1}, {"round", 1}, {"trunc", 1},
        {"min", 2}, {"max", 2}, {"pow", 2}, {"hypot", 2},
    };
    int want = -1;
    for (size_t i = 0; i < sizeof(KNOWN) / sizeof(KNOWN[0]); i++) {
        if (strcmp(KNOWN[i].name, f) == 0) {
            want = KNOWN[i].args;
        }
    }
    if (want < 0) {
        p->at = at;
        fail(p, "unknown function");
        return 0;
    }
    if (n != want) {
        fail(p, want == 1 ? "takes one value" : "takes two values");
        return 0;
    }
    double x = a[0], y = a[1];
    if (!strcmp(f, "sin")) return sin(ang_in(p, x));
    if (!strcmp(f, "cos")) return cos(ang_in(p, x));
    if (!strcmp(f, "tan")) return tan(ang_in(p, x));
    if (!strcmp(f, "asin")) return ang_out(p, asin(x));
    if (!strcmp(f, "acos")) return ang_out(p, acos(x));
    if (!strcmp(f, "atan")) return ang_out(p, atan(x));
    if (!strcmp(f, "atan2")) return ang_out(p, atan2(x, y));
    if (!strcmp(f, "sinh")) return sinh(x);
    if (!strcmp(f, "cosh")) return cosh(x);
    if (!strcmp(f, "tanh")) return tanh(x);
    if (!strcmp(f, "sqrt")) return sqrt(x);
    if (!strcmp(f, "cbrt")) return cbrt(x);
    if (!strcmp(f, "abs")) return fabs(x);
    if (!strcmp(f, "ln")) return log(x);
    if (!strcmp(f, "log")) return log10(x);
    if (!strcmp(f, "log2")) return log2(x);
    if (!strcmp(f, "exp")) return exp(x);
    if (!strcmp(f, "floor")) return floor(x);
    if (!strcmp(f, "ceil")) return ceil(x);
    if (!strcmp(f, "round")) return round(x);
    if (!strcmp(f, "trunc")) return trunc(x);
    if (!strcmp(f, "min")) return x < y ? x : y;
    if (!strcmp(f, "max")) return x > y ? x : y;
    if (!strcmp(f, "pow")) return pow(x, y);
    return hypot(x, y);
}

static double r_primary(P *p)
{
    ws(p);
    if (++p->depth > 64) {
        fail(p, "too deeply nested");
        return 0;
    }
    double v = 0;
    uint64_t u;
    char name[CALC_NAME_LEN];
    if (accept(p, '(')) {
        v = r_expr(p);
        if (!accept(p, ')')) {
            fail(p, ") expected");
        }
    } else if (radix_num(p, &u)) {
        v = (double)u;
    } else if (isdigit((unsigned char)*p->p) || (*p->p == '.' && isdigit((unsigned char)p->p[1]))) {
        char *end;
        v = strtod(p->p, &end);
        /* "2e" alone, "3em": strtod leaves the e when no exponent follows */
        p->p = end;
        v = si_suffix(p, v);
    } else if (ident(p, name, sizeof(name))) {
        ws(p);
        if (*p->p == '(') {
            v = r_call(p, name);
        } else if (!strcmp(name, "pi")) {
            v = M_PI;
        } else if (!strcmp(name, "e")) {
            v = M_E;
        } else if (!strcmp(name, "ans")) {
            v = p->c->ans;
        } else if (!strcmp(name, "x") && p->c->has_x) {
            v = p->c->x;
        } else {
            double *r = var_ref(p->c, name, false);
            if (!r) {
                fail(p, "unknown name");
            } else {
                v = *r;
            }
        }
    } else {
        fail(p, *p->p ? "unexpected character" : "incomplete");
    }
    p->depth--;
    /* postfix factorial */
    while (accept(p, '!')) {
        if (v < 0 || v > 170 || v != floor(v)) {
            fail(p, "! takes a whole number 0-170");
            return 0;
        }
        double f = 1;
        for (int i = 2; i <= (int)v; i++) {
            f *= i;
        }
        v = f;
    }
    return v;
}

static double r_unary(P *p);

static double r_power(P *p)
{
    double b = r_primary(p);
    if (accept(p, '^')) {
        double e = r_unary(p);         /* right-assoc: 2^3^2 = 2^9, 2^-1 */
        return pow(b, e);
    }
    return b;
}

static double r_unary(P *p)
{
    if (accept(p, '-')) {
        return -r_unary(p);
    }
    if (accept(p, '+')) {
        return r_unary(p);
    }
    return r_power(p);
}

static double r_term(P *p)
{
    double v = r_unary(p);
    while (!p->err) {
        ws(p);
        char ch = *p->p;
        if (ch == '*' || ch == '/' || ch == '%') {
            p->p++;
            double b = r_unary(p);
            if (ch == '*') {
                v *= b;
            } else if (b == 0) {
                fail(p, "division by zero");
                return 0;
            } else {
                v = ch == '/' ? v / b : fmod(v, b);
            }
        } else if (ch == '(' || ident_start(ch) || isdigit((unsigned char)ch)) {
            v *= r_unary(p);            /* implicit: 2pi, 3(1+2), 2 sqrt(2) */
        } else {
            break;
        }
    }
    return v;
}

static double r_expr(P *p)
{
    double v = r_term(p);
    while (!p->err) {
        if (accept(p, '+')) {
            v += r_term(p);
        } else if (accept(p, '-')) {
            v -= r_term(p);
        } else {
            break;
        }
    }
    return v;
}

/* ================= integer mode ================= */

static int64_t i_or(P *p);

static int64_t i_primary(P *p)
{
    ws(p);
    if (++p->depth > 64) {
        fail(p, "too deeply nested");
        return 0;
    }
    int64_t v = 0;
    uint64_t u;
    char name[CALC_NAME_LEN];
    if (accept(p, '(')) {
        v = i_or(p);
        if (!accept(p, ')')) {
            fail(p, ") expected");
        }
    } else if (radix_num(p, &u)) {
        v = (int64_t)u;
    } else if (isdigit((unsigned char)*p->p)) {
        char *end;
        u = strtoull(p->p, &end, 10);
        if (*end == '.') {
            p->p = end;
            fail(p, "whole numbers only");
        }
        p->p = end;
        v = (int64_t)u;
    } else if (ident(p, name, sizeof(name))) {
        if (!strcmp(name, "ans")) {
            v = p->c->ians;
        } else {
            fail(p, "unknown name");
        }
    } else {
        fail(p, *p->p ? "unexpected character" : "incomplete");
    }
    p->depth--;
    return v;
}

static int64_t i_unary(P *p)
{
    if (accept(p, '-')) {
        return (int64_t)(0 - (uint64_t)i_unary(p));
    }
    if (accept(p, '~')) {
        return ~i_unary(p);
    }
    if (accept(p, '+')) {
        return i_unary(p);
    }
    return i_primary(p);
}

static int64_t i_mul(P *p)
{
    int64_t v = i_unary(p);
    while (!p->err) {
        ws(p);
        char ch = *p->p;
        if (ch != '*' && ch != '/' && ch != '%') {
            break;
        }
        p->p++;
        int64_t b = i_unary(p);
        if (ch == '*') {
            v = (int64_t)((uint64_t)v * (uint64_t)b);
        } else if (b == 0) {
            fail(p, "division by zero");
            return 0;
        } else if (p->c->is_signed) {
            v = ch == '/' ? v / b : v % b;
        } else {
            v = (int64_t)(ch == '/' ? (uint64_t)v / (uint64_t)b : (uint64_t)v % (uint64_t)b);
        }
    }
    return v;
}

static int64_t i_add(P *p)
{
    int64_t v = i_mul(p);
    while (!p->err) {
        if (accept(p, '+')) {
            v = (int64_t)((uint64_t)v + (uint64_t)i_mul(p));
        } else if (accept(p, '-')) {
            v = (int64_t)((uint64_t)v - (uint64_t)i_mul(p));
        } else {
            break;
        }
    }
    return v;
}

static int64_t i_shift(P *p)
{
    int64_t v = i_add(p);
    while (!p->err) {
        ws(p);
        bool l = p->p[0] == '<' && p->p[1] == '<', r = p->p[0] == '>' && p->p[1] == '>';
        if (!l && !r) {
            break;
        }
        p->p += 2;
        int64_t b = i_add(p);
        if (b < 0 || b > 63) {
            fail(p, "shift by 0-63");
            return 0;
        }
        v = l ? (int64_t)((uint64_t)v << b) : p->c->is_signed ? v >> b : (int64_t)((uint64_t)v >> b);
    }
    return v;
}

static int64_t i_and(P *p)
{
    int64_t v = i_shift(p);
    while (!p->err && (ws(p), *p->p == '&')) {
        p->p++;
        v &= i_shift(p);
    }
    return v;
}

static int64_t i_xor(P *p)
{
    int64_t v = i_and(p);
    while (!p->err && accept(p, '^')) {
        v ^= i_and(p);
    }
    return v;
}

static int64_t i_or(P *p)
{
    int64_t v = i_xor(p);
    while (!p->err && accept(p, '|')) {
        v |= i_xor(p);
    }
    return v;
}

static int64_t cut(const calc_ctx_t *c, int64_t v)
{
    if (c->bits >= 64 || c->bits <= 0) {
        return v;
    }
    uint64_t m = (1ULL << c->bits) - 1, u = (uint64_t)v & m;
    if (c->is_signed && (u >> (c->bits - 1)) & 1) {
        u |= ~m;
    }
    return (int64_t)u;
}

/* ================= entry ================= */

static bool run(calc_ctx_t *c, const char *s, calc_result_t *r, bool keep)
{
    memset(r, 0, sizeof(*r));
    P p = {.s = s, .p = s, .c = c};
    /* "name = expr" */
    char name[CALC_NAME_LEN] = "";
    if (!c->integer) {
        const char *q = s;
        while (*q == ' ') {
            q++;
        }
        if (ident_start(*q)) {
            const char *n0 = q;
            while (isalnum((unsigned char)*q) || *q == '_') {
                q++;
            }
            const char *n1 = q;
            while (*q == ' ') {
                q++;
            }
            if (*q == '=' && q[1] != '=') {
                snprintf(name, sizeof(name), "%.*s", (int)(n1 - n0), n0);
                if (!strcmp(name, "pi") || !strcmp(name, "e") || !strcmp(name, "ans") || !strcmp(name, "x")) {
                    r->err = "that name is taken";
                    r->err_pos = (int)(n0 - s);
                    return false;
                }
                p.p = q + 1;
            }
        }
    }
    ws(&p);
    if (!*p.p) {
        r->err = "empty";
        return false;
    }
    if (c->integer) {
        r->i = cut(c, i_or(&p));
    } else {
        r->v = r_expr(&p);
    }
    ws(&p);
    if (!p.err && *p.p) {
        fail(&p, *p.p == ')' ? "unmatched )" : "unexpected character");
    }
    if (!p.err && !c->integer && (isnan(r->v) || isinf(r->v))) {
        p.at = s;
        fail(&p, isnan(r->v) ? "not a number" : "too big");
    }
    if (p.err) {
        r->err = p.err;
        r->err_pos = (int)(p.at - s);
        return false;
    }
    if (!keep) {
        if (c->integer) {
            c->ians = r->i;
        } else {
            c->ans = r->v;
            if (name[0]) {
                *var_ref(c, name, true) = r->v;
                snprintf(r->assigned, sizeof(r->assigned), "%s", name);
            }
        }
    }
    return true;
}

bool calc_eval(calc_ctx_t *c, const char *s, calc_result_t *r)
{
    return run(c, s, r, false);
}

bool calc_peek(calc_ctx_t *c, const char *s, calc_result_t *r)
{
    return run(c, s, r, true);
}

bool calc_number(const char *s, double *v)
{
    calc_ctx_t c = {0};
    calc_result_t r;
    if (!calc_peek(&c, s, &r)) {
        return false;
    }
    *v = r.v;
    return true;
}

/* ================= formatting ================= */

void calc_fmt(double v, char *out, size_t n)
{
    if (v == 0) {
        v = 0;                          /* no "-0" */
    }
    if (fabs(v) < 1e15 && v == floor(v)) {
        snprintf(out, n, "%.0f", v);
    } else {
        snprintf(out, n, "%.12g", v);
    }
}

void calc_fmt_si(double v, char *out, size_t n)
{
    static const char PRE[] = {'p', 'n', 'u', 'm', 0, 'k', 'M', 'G', 'T'};
    if (v == 0 || !isfinite(v)) {
        calc_fmt(v, out, n);
        return;
    }
    int e = (int)floor(log10(fabs(v)) / 3);
    if (e < -4 || e > 4) {
        snprintf(out, n, "%.4g", v);
        return;
    }
    double m = v / pow(1000, e);
    if (fabs(m) >= 999.95) {            /* 999.96 rounds to 1000: next prefix */
        e++;
        m /= 1000;
    }
    char num[24];
    snprintf(num, sizeof(num), "%.4g", m);
    snprintf(out, n, "%s%c", num, PRE[e + 4] ? PRE[e + 4] : ' ');
    size_t l = strlen(out);
    if (l && out[l - 1] == ' ') {
        out[l - 1] = 0;
    }
}

void calc_fmt_money(double v, char *out, size_t n)
{
    char tmp[40];
    double r = round(v * 100) / 100;
    if (r == floor(r)) {
        snprintf(tmp, sizeof(tmp), "%.0f", fabs(r));
    } else {
        snprintf(tmp, sizeof(tmp), "%.2f", fabs(r));
    }
    char *dot = strchr(tmp, '.');
    int ilen = dot ? (int)(dot - tmp) : (int)strlen(tmp);
    char buf[56];
    int k = 0;
    if (r < 0) {
        buf[k++] = '-';
    }
    for (int i = 0; i < ilen; i++) {
        buf[k++] = tmp[i];
        if ((ilen - i - 1) % 3 == 0 && i < ilen - 1) {
            buf[k++] = ',';
        }
    }
    buf[k] = 0;
    if (dot) {
        snprintf(buf + k, sizeof(buf) - k, "%s", dot);
    }
    snprintf(out, n, "%s", buf);
}
