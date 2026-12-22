/*
 * Expression evaluation for the Calculator (ui_calc.c), plain C so it can be tested on a
 * computer (tests/calc).
 *
 * Real mode:    2*(3+4)^2  sqrt(2)  sin(30)  4.7k  1e-3  5!  r = 2.2k  pi*r^2  ans/2
 *               + - * / % (remainder) ^ (power) ! (factorial), implicit * ("2pi", "3(1+2)"),
 *               SI suffixes p n u m k M G T right after a number, 0x / 0b / 0o numbers,
 *               functions sin cos tan asin acos atan atan2 sinh cosh tanh sqrt cbrt abs ln log
 *               log2 exp floor ceil round trunc min max pow hypot, constants pi e, variable ans
 * Integer mode: 64-bit, C operators: + - * / % & | ^ (xor) ~ << >>, 0x / 0b / 0o, ans;
 *               the result is cut to `bits` and read as signed or unsigned
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CALC_VARS     16
#define CALC_NAME_LEN 12

typedef struct {
    bool deg;                    /* trig in degrees */
    double ans;
    struct {
        char name[CALC_NAME_LEN];
        double v;
    } var[CALC_VARS];
    int nvars;
    /* graph: the variable x */
    bool has_x;
    double x;
    /* integer mode */
    bool integer;
    int bits;                    /* 8, 16, 32, 64 */
    bool is_signed;
    int64_t ians;
} calc_ctx_t;

typedef struct {
    double v;                    /* real mode */
    int64_t i;                   /* integer mode: cut to bits, sign-extended when signed */
    char assigned[CALC_NAME_LEN];/* "r = ..." stored a variable */
    const char *err;             /* NULL: fine */
    int err_pos;                 /* where in the text */
} calc_result_t;

/** Evaluate s; on success also sets ans (unless only a variable was assigned... it is set too). */
bool calc_eval(calc_ctx_t *c, const char *s, calc_result_t *r);
/** Same, but ans and variables are left alone (live preview while typing). */
bool calc_peek(calc_ctx_t *c, const char *s, calc_result_t *r);

/** Normal: up to 12 significant digits, no exponent below 1e15. */
void calc_fmt(double v, char *out, size_t n);
/** Engineering with SI prefixes: 4.7k, 12.5m, 3.3; 4 significant digits. */
void calc_fmt_si(double v, char *out, size_t n);
/** Thousands separators: 1,234,567.89 (2 decimals at most, none when whole). */
void calc_fmt_money(double v, char *out, size_t n);
/** Parse a number with an SI suffix or a small expression ("4.7k", "3.3-2"); false if not. */
bool calc_number(const char *s, double *v);
