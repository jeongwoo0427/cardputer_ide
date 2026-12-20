/*
 * pycheck: the device's MicroPython parser and compiler, built for WebAssembly
 * (WASI), so the web IDE can show Python syntax errors while you type without
 * asking the Cardputer anything. Same sources, same config, same messages as a
 * run on the device; it only compiles, it never runs the code.
 *
 *   pycheck file.py [file.py ...]
 *   per file with an error, on stdout:  file:LINE: SyntaxError: message
 *   exit code: 0 all fine, 1 an error was found
 *
 * Built by tools/build-pycheck.sh; packed into the IDE's toolchain.bin.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "py/compile.h"
#include "py/gc.h"
#include "py/lexer.h"
#include "py/builtin.h"
#include "py/mperrno.h"
#include "py/nlr.h"
#include "py/parse.h"
#include "py/runtime.h"
#include "py/stackctrl.h"

#define HEAP_SIZE   (2 * 1024 * 1024)
static char s_heap[HEAP_SIZE];

/* the firmware's user modules: only their names matter here (never imported) */
const mp_obj_module_t cide_gpio_module = {.base = {&mp_type_module}, .globals = (mp_obj_dict_t *)&mp_const_empty_dict_obj};
const mp_obj_module_t cide_reg_module = {.base = {&mp_type_module}, .globals = (mp_obj_dict_t *)&mp_const_empty_dict_obj};
const mp_obj_module_t cide_time_module = {.base = {&mp_type_module}, .globals = (mp_obj_dict_t *)&mp_const_empty_dict_obj};

void pf_python_vm_hook(void) {}

/* Never collect: a fresh instance per check and 2 MB is plenty, and a wasm
 * stack can't be scanned for roots anyway (a full heap is a MemoryError). */
void gc_collect(void)
{
}

void nlr_jump_fail(void *val)
{
    printf("?:0: Error: internal (nlr)\n");
    exit(2);
}

mp_import_stat_t mp_import_stat(const char *path)
{
    return MP_IMPORT_STAT_NO_EXIST;
}

mp_lexer_t *mp_lexer_new_from_file(qstr filename)
{
    mp_raise_OSError(MP_ENOENT);
}

static char *read_all(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    size_t cap = 4096, n = 0;
    char *b = malloc(cap);
    size_t r;
    while (b && (r = fread(b + n, 1, cap - n, f)) > 0) {
        n += r;
        if (n == cap) {
            cap *= 2;
            b = realloc(b, cap);
        }
    }
    fclose(f);
    *len = n;
    return b;
}

/* "SyntaxError: invalid syntax" and the line of the innermost traceback entry */
static void report(const char *name, mp_obj_t exc)
{
    size_t n = 0, *tb = NULL;
    mp_obj_exception_get_traceback(exc, &n, &tb);
    int line = n >= 3 ? (int)tb[n - 2] : 0;   /* entries: file, line, block */
    vstr_t v;
    mp_print_t pr;
    vstr_init_print(&v, 64, &pr);
    mp_obj_print_helper(&pr, exc, PRINT_EXC);
    printf("%s:%d: %s\n", name, line, vstr_null_terminated_str(&v));
    vstr_clear(&v);
}

int main(int argc, char *argv[])
{
    volatile int stack_top;
    mp_stack_set_top((void *)&stack_top);
    mp_stack_set_limit(900 * 1024);         /* of the 1 MB linked in */
    gc_init(s_heap, s_heap + HEAP_SIZE);
    mp_init();
    int bad = 0;
    for (int i = 1; i < argc; i++) {
        size_t len = 0;
        char *src = read_all(argv[i], &len);
        if (!src) {
            printf("%s:0: Error: cannot read the file\n", argv[i]);
            bad = 1;
            continue;
        }
        nlr_buf_t nlr;
        if (nlr_push(&nlr) == 0) {
            mp_lexer_t *lex = mp_lexer_new_from_str_len(qstr_from_str(argv[i]), src, len, 0);
            qstr source_name = lex->source_name;
            mp_parse_tree_t tree = mp_parse(lex, MP_PARSE_FILE_INPUT);
            mp_compile(&tree, source_name, false);
            nlr_pop();
        } else {
            report(argv[i], MP_OBJ_FROM_PTR(nlr.ret_val));
            bad = 1;
        }
        free(src);
    }
    fflush(stdout);
    return bad;
}
