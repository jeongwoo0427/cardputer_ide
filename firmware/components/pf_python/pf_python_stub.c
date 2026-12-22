/* Build without MicroPython (idf.py -DCIDE_NO_PYTHON=1): .py apps are refused. */
#include <errno.h>
#include <string.h>
#include "pf_python.h"

void pf_python_run(const char *path, int argc, char *argv[], pf_run_result_t *res)
{
    memset(res, 0, sizeof(*res));
    res->err = -ENOSYS;
    strlcpy(res->error, "this firmware was built without Python", sizeof(res->error));
}

void pf_python_request_stop(void)
{
}

void pf_python_repl(pf_run_result_t *res)
{
    pf_python_run(NULL, 0, NULL, res);
}

bool pf_python_repl_input(const char *line)
{
    return false;
}

void pf_python_repl_interrupt(void)
{
}

bool pf_python_repl_active(void)
{
    return false;
}

bool pf_python_repl_idle(void)
{
    return false;
}

bool pf_python_repl_complete(const char *text, char *out, size_t out_len)
{
    return false;
}

bool pf_python_repl_take_drew(void)
{
    return false;
}
