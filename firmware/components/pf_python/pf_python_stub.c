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
